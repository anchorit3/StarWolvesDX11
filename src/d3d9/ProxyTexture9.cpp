#include "ProxyTexture9.h"
#include "ProxyDevice9.h"
#include "TextureOverride.h"
#include "../config/Logger.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <mutex>
#include <unordered_set>

namespace sw {

namespace {

std::mutex g_liveTexMutex;
std::unordered_set<ProxyTexture9*> g_liveGpuTextures;
std::atomic<bool> g_pendingOverrideRefresh{false};

bool ContainsCaseInsensitive(const std::string& haystack, const char* needle) {
    if (haystack.empty() || !needle) return false;
    std::string hLower = haystack;
    std::string nLower = needle;
    for (char& c : hLower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (char& c : nLower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return hLower.find(nLower) != std::string::npos;
}

uint32_t CalcMipCount(uint32_t w, uint32_t h) {
    uint32_t levels = 1;
    while (w > 1 || h > 1) {
        w = std::max(1u, w >> 1);
        h = std::max(1u, h >> 1);
        levels++;
    }
    return levels;
}

void CalcSurfaceLayout(D3DFORMAT fmt, UINT w, UINT h, UINT& outPitch, UINT& outTotalBytes) {
    if (fmt == D3DFMT_DXT1) {
        UINT bw = std::max(1u, (w + 3u) / 4u);
        UINT bh = std::max(1u, (h + 3u) / 4u);
        outPitch = bw * 8u;
        outTotalBytes = outPitch * bh;
        return;
    }
    if (fmt == D3DFMT_DXT2 || fmt == D3DFMT_DXT3 || fmt == D3DFMT_DXT4 || fmt == D3DFMT_DXT5) {
        UINT bw = std::max(1u, (w + 3u) / 4u);
        UINT bh = std::max(1u, (h + 3u) / 4u);
        outPitch = bw * 16u;
        outTotalBytes = outPitch * bh;
        return;
    }

    UINT bpp = 4;
    switch (fmt) {
    case D3DFMT_R8G8B8:   bpp = 3; break;
    case D3DFMT_R5G6B5:
    case D3DFMT_X1R5G5B5:
    case D3DFMT_A1R5G5B5:
    case D3DFMT_A4R4G4B4:
    case D3DFMT_A8L8:     bpp = 2; break;
    case D3DFMT_L8:
    case D3DFMT_A8:       bpp = 1; break;
    default:              bpp = 4; break;
    }
    outPitch = (w * bpp + 3u) & ~3u;
    outTotalBytes = outPitch * h;
}

} // namespace

RHIFormat D3DFormatToRHI(D3DFORMAT fmt) {
    switch (fmt) {
    case D3DFMT_A8R8G8B8: return RHIFormat::B8G8R8A8_UNorm;
    case D3DFMT_X8R8G8B8: return RHIFormat::B8G8R8X8_UNorm;
    case D3DFMT_R8G8B8:   return RHIFormat::R8G8B8_Expand;
    case D3DFMT_R5G6B5:   return RHIFormat::R5G6B5_Expand;
    case D3DFMT_A1R5G5B5:
    case D3DFMT_X1R5G5B5: return RHIFormat::A1R5G5B5_Expand;
    case D3DFMT_A4R4G4B4: return RHIFormat::A4R4G4B4_Expand;
    case D3DFMT_L8:       return RHIFormat::L8_Expand;
    case D3DFMT_A8L8:     return RHIFormat::A8L8_Expand;
    case D3DFMT_A8:       return RHIFormat::A8_Expand;
    case D3DFMT_DXT1:     return RHIFormat::BC1_UNorm;
    case D3DFMT_DXT2:
    case D3DFMT_DXT3:     return RHIFormat::BC2_UNorm;
    case D3DFMT_DXT4:
    case D3DFMT_DXT5:     return RHIFormat::BC3_UNorm;
    default:              return RHIFormat::B8G8R8A8_UNorm;
    }
}

// ============================================================================
// ProxySurface9
// ============================================================================

ProxySurface9::ProxySurface9(ProxyDevice9* dev, ProxyTexture9* parentTex, UINT level,
                             UINT width, UINT height, D3DFORMAT format, D3DPOOL pool, DWORD usage)
    : m_device(dev), m_deviceAlive(dev ? dev->GetAliveFlag() : nullptr),
      m_parentTex(parentTex), m_level(level),
      m_width(std::max(1u, width)), m_height(std::max(1u, height)),
      m_format(format), m_pool(pool), m_usage(usage) {
    if (m_parentTex) {
        UINT totalBytes = 0;
        CalcSurfaceLayout(m_format, m_width, m_height, m_pitch, totalBytes);
        m_data.resize(totalBytes, 0);
    }
}

HRESULT STDMETHODCALLTYPE ProxySurface9::QueryInterface(REFIID riid, void** ppvObj) {
    if (!ppvObj) return E_POINTER;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IDirect3DResource9) || riid == __uuidof(IDirect3DSurface9)) {
        AddRef();
        *ppvObj = this;
        return S_OK;
    }
    *ppvObj = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE ProxySurface9::AddRef() {
    if (m_parentTex) {
        return m_parentTex->AddRef();
    }
    return ++m_refCount;
}

ULONG STDMETHODCALLTYPE ProxySurface9::Release() {
    if (m_parentTex) {
        return m_parentTex->Release();
    }
    ULONG r = --m_refCount;
    if (r == 0) {
        delete this;
    }
    return r;
}

HRESULT STDMETHODCALLTYPE ProxySurface9::GetDevice(IDirect3DDevice9** ppDevice) {
    if (!ppDevice) return D3DERR_INVALIDCALL;
    if (!m_deviceAlive || !m_deviceAlive->load(std::memory_order_acquire) || !m_device) {
        *ppDevice = nullptr;
        return D3DERR_INVALIDCALL;
    }
    *ppDevice = m_device;
    m_device->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxySurface9::SetPrivateData(REFGUID, const void*, DWORD, DWORD) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxySurface9::GetPrivateData(REFGUID, void*, DWORD*) { return D3DERR_NOTFOUND; }
HRESULT STDMETHODCALLTYPE ProxySurface9::FreePrivateData(REFGUID) { return D3D_OK; }
DWORD   STDMETHODCALLTYPE ProxySurface9::SetPriority(DWORD PriorityNew) { DWORD old = m_priority; m_priority = PriorityNew; return old; }
DWORD   STDMETHODCALLTYPE ProxySurface9::GetPriority() { return m_priority; }
void    STDMETHODCALLTYPE ProxySurface9::PreLoad() {}
D3DRESOURCETYPE STDMETHODCALLTYPE ProxySurface9::GetType() { return D3DRTYPE_SURFACE; }

HRESULT STDMETHODCALLTYPE ProxySurface9::GetContainer(REFIID riid, void** ppContainer) {
    if (m_parentTex) {
        return m_parentTex->QueryInterface(riid, ppContainer);
    }
    return E_NOINTERFACE;
}

HRESULT STDMETHODCALLTYPE ProxySurface9::GetDesc(D3DSURFACE_DESC* pDesc) {
    if (!pDesc) return D3DERR_INVALIDCALL;
    pDesc->Format = m_format;
    pDesc->Type = D3DRTYPE_SURFACE;
    pDesc->Usage = m_usage;
    pDesc->Pool = m_pool;
    pDesc->MultiSampleType = D3DMULTISAMPLE_NONE;
    pDesc->MultiSampleQuality = 0;
    pDesc->Width = m_width;
    pDesc->Height = m_height;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxySurface9::LockRect(D3DLOCKED_RECT* pLockedRect, const RECT* pRect, DWORD Flags) {
    if (!pLockedRect || m_data.empty()) return D3DERR_INVALIDCALL;
    m_locked = true;
    m_readOnly = (Flags & D3DLOCK_READONLY) != 0;
    pLockedRect->Pitch = static_cast<INT>(m_pitch);

    if (pRect) {
        if (m_format == D3DFMT_DXT1 || m_format == D3DFMT_DXT2 || m_format == D3DFMT_DXT3 ||
            m_format == D3DFMT_DXT4 || m_format == D3DFMT_DXT5) {
            UINT blockBytes = (m_format == D3DFMT_DXT1) ? 8u : 16u;
            UINT bx = static_cast<UINT>(pRect->left) / 4u;
            UINT by = static_cast<UINT>(pRect->top) / 4u;
            pLockedRect->pBits = m_data.data() + by * m_pitch + bx * blockBytes;
        } else {
            UINT bpp = m_pitch / std::max(1u, m_width);
            pLockedRect->pBits = m_data.data() + static_cast<size_t>(pRect->top) * m_pitch + static_cast<size_t>(pRect->left) * bpp;
        }
    } else {
        pLockedRect->pBits = m_data.data();
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxySurface9::UnlockRect() {
    if (m_locked && !m_readOnly && m_parentTex) {
        m_parentTex->UploadMip(m_level);
    }
    m_locked = false;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxySurface9::GetDC(HDC*) { return D3DERR_INVALIDCALL; }
HRESULT STDMETHODCALLTYPE ProxySurface9::ReleaseDC(HDC) { return D3D_OK; }

void ProxySurface9::CopyFromSurface(const ProxySurface9* src) {
    if (!src || m_data.size() != src->m_data.size()) return;
    std::memcpy(m_data.data(), src->m_data.data(), m_data.size());
}

// ============================================================================
// ProxyTexture9
// ============================================================================

ProxyTexture9::ProxyTexture9(ProxyDevice9* dev, UINT width, UINT height, UINT levels,
                             DWORD usage, D3DFORMAT format, D3DPOOL pool, const std::string& debugName)
    : m_device(dev), m_deviceAlive(dev ? dev->GetAliveFlag() : nullptr),
      m_width(std::max(1u, width)), m_height(std::max(1u, height)),
      m_usage(usage), m_format(format), m_pool(pool), m_debugName(debugName) {
    m_levels = (levels == 0) ? CalcMipCount(m_width, m_height) : levels;
    m_isUI = ContainsCaseInsensitive(m_debugName, "gui\\") ||
             ContainsCaseInsensitive(m_debugName, "gui/") ||
             ContainsCaseInsensitive(m_debugName, "font");

    UINT w = m_width;
    UINT h = m_height;
    for (UINT i = 0; i < m_levels; ++i) {
        m_surfaces.push_back(std::make_unique<ProxySurface9>(dev, this, i, w, h, format, pool, usage));
        w = std::max(1u, w >> 1);
        h = std::max(1u, h >> 1);
    }

    // Create GPU texture for DEFAULT / MANAGED pools (SYSTEMMEM / SCRATCH are CPU-only staging)
    if (pool != D3DPOOL_SYSTEMMEM && pool != D3DPOOL_SCRATCH &&
        m_deviceAlive && m_deviceAlive->load(std::memory_order_acquire) &&
        m_device && m_device->GetBackend()) {
        {
            std::lock_guard<std::mutex> lock(g_liveTexMutex);
            g_liveGpuTextures.insert(this);
        }
        if (!TryApplyOverride(false)) {
            TextureDesc td{};
            td.width = m_width;
            td.height = m_height;
            td.mipLevels = m_levels;
            td.format = D3DFormatToRHI(format);
            td.isRenderTarget = (usage & D3DUSAGE_RENDERTARGET) != 0;
            td.isDynamic = (usage & D3DUSAGE_DYNAMIC) != 0;
            td.debugName = m_debugName;
            m_handle = m_device->GetBackend()->CreateTexture(td);
        }
    }
}

ProxyTexture9::~ProxyTexture9() {
    {
        std::lock_guard<std::mutex> lock(g_liveTexMutex);
        g_liveGpuTextures.erase(this);
    }
    if (m_isOverridden) {
        TextureOverrideManager::Get().OnOverrideDestroyed();
        m_isOverridden = false;
    }
    if (m_deviceAlive && m_deviceAlive->load(std::memory_order_acquire) &&
        m_device && m_device->GetBackend() && m_handle != 0) {
        m_device->GetBackend()->DestroyTexture(m_handle);
    }
    m_handle = 0;
}

HRESULT STDMETHODCALLTYPE ProxyTexture9::QueryInterface(REFIID riid, void** ppvObj) {
    if (!ppvObj) return E_POINTER;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IDirect3DResource9) ||
        riid == __uuidof(IDirect3DBaseTexture9) || riid == __uuidof(IDirect3DTexture9)) {
        AddRef();
        *ppvObj = this;
        return S_OK;
    }
    *ppvObj = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE ProxyTexture9::AddRef() {
    return ++m_refCount;
}

ULONG STDMETHODCALLTYPE ProxyTexture9::Release() {
    ULONG r = --m_refCount;
    if (r == 0) {
        delete this;
    }
    return r;
}

HRESULT STDMETHODCALLTYPE ProxyTexture9::GetDevice(IDirect3DDevice9** ppDevice) {
    if (!ppDevice) return D3DERR_INVALIDCALL;
    if (!m_deviceAlive || !m_deviceAlive->load(std::memory_order_acquire) || !m_device) {
        *ppDevice = nullptr;
        return D3DERR_INVALIDCALL;
    }
    *ppDevice = m_device;
    m_device->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyTexture9::SetPrivateData(REFGUID, const void*, DWORD, DWORD) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyTexture9::GetPrivateData(REFGUID, void*, DWORD*) { return D3DERR_NOTFOUND; }
HRESULT STDMETHODCALLTYPE ProxyTexture9::FreePrivateData(REFGUID) { return D3D_OK; }
DWORD   STDMETHODCALLTYPE ProxyTexture9::SetPriority(DWORD PriorityNew) { DWORD old = m_priority; m_priority = PriorityNew; return old; }
DWORD   STDMETHODCALLTYPE ProxyTexture9::GetPriority() { return m_priority; }
void    STDMETHODCALLTYPE ProxyTexture9::PreLoad() {}
D3DRESOURCETYPE STDMETHODCALLTYPE ProxyTexture9::GetType() { return D3DRTYPE_TEXTURE; }

DWORD   STDMETHODCALLTYPE ProxyTexture9::SetLOD(DWORD LODNew) { DWORD old = m_lod; m_lod = LODNew; return old; }
DWORD   STDMETHODCALLTYPE ProxyTexture9::GetLOD() { return m_lod; }
DWORD   STDMETHODCALLTYPE ProxyTexture9::GetLevelCount() { return m_levels; }
HRESULT STDMETHODCALLTYPE ProxyTexture9::SetAutoGenFilterType(D3DTEXTUREFILTERTYPE FilterType) { m_autoGenFilter = FilterType; return D3D_OK; }
D3DTEXTUREFILTERTYPE STDMETHODCALLTYPE ProxyTexture9::GetAutoGenFilterType() { return m_autoGenFilter; }
void    STDMETHODCALLTYPE ProxyTexture9::GenerateMipSubLevels() {}

HRESULT STDMETHODCALLTYPE ProxyTexture9::GetLevelDesc(UINT Level, D3DSURFACE_DESC* pDesc) {
    if (Level >= m_surfaces.size()) return D3DERR_INVALIDCALL;
    return m_surfaces[Level]->GetDesc(pDesc);
}

HRESULT STDMETHODCALLTYPE ProxyTexture9::GetSurfaceLevel(UINT Level, IDirect3DSurface9** ppSurfaceLevel) {
    if (!ppSurfaceLevel || Level >= m_surfaces.size()) return D3DERR_INVALIDCALL;
    m_surfaces[Level]->AddRef();
    *ppSurfaceLevel = m_surfaces[Level].get();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyTexture9::LockRect(UINT Level, D3DLOCKED_RECT* pLockedRect, const RECT* pRect, DWORD Flags) {
    if (Level >= m_surfaces.size()) return D3DERR_INVALIDCALL;
    return m_surfaces[Level]->LockRect(pLockedRect, pRect, Flags);
}

HRESULT STDMETHODCALLTYPE ProxyTexture9::UnlockRect(UINT Level) {
    if (Level >= m_surfaces.size()) return D3DERR_INVALIDCALL;
    return m_surfaces[Level]->UnlockRect();
}

HRESULT STDMETHODCALLTYPE ProxyTexture9::AddDirtyRect(const RECT*) { return D3D_OK; }

bool ProxyTexture9::TryApplyOverride(bool forceReload) {
    if ((m_isOverridden && !forceReload) || m_debugName.empty() ||
        !m_deviceAlive || !m_deviceAlive->load(std::memory_order_acquire) ||
        !m_device || !m_device->GetBackend()) {
        return false;
    }
    if ((m_usage & D3DUSAGE_RENDERTARGET) != 0 || (m_usage & D3DUSAGE_DYNAMIC) != 0) {
        return false;
    }

    LoadedDDSTexture dds{};
    if (!TextureOverrideManager::Get().TryLoadOverride(m_debugName, dds)) {
        return false;
    }

    auto* backend = m_device->GetBackend();
    TextureDesc td{};
    td.width = dds.width;
    td.height = dds.height;
    td.mipLevels = dds.mipLevels;
    td.format = dds.format;
    td.isRenderTarget = false;
    td.isDynamic = false;
    td.debugName = m_debugName;

    const TextureHandle newHandle = backend->CreateTexture(td);
    if (newHandle == 0) {
        return false;
    }

    if (m_handle != 0) {
        backend->DestroyTexture(m_handle);
    }
    m_handle = newHandle;

    for (uint32_t m = 0; m < dds.mipLevels; ++m) {
        const auto& slice = dds.mips[m];
        backend->UpdateTextureMip(m_handle, m, dds.storage.data() + slice.offset, slice.rowPitch);
    }

    const bool wasOverridden = m_isOverridden;
    m_isOverridden = true;
    m_overrideFilePath = dds.resolvedPath;
    if (!wasOverridden) {
        TextureOverrideManager::Get().OnOverrideCreated();
    }
    m_device->SyncBoundTextureHandles();
    return true;
}

bool ProxyTexture9::RestoreOriginalTexture() {
    if (!m_isOverridden ||
        !m_deviceAlive || !m_deviceAlive->load(std::memory_order_acquire) ||
        !m_device || !m_device->GetBackend()) {
        return false;
    }

    auto* backend = m_device->GetBackend();
    TextureDesc td{};
    td.width = m_width;
    td.height = m_height;
    td.mipLevels = m_levels;
    td.format = D3DFormatToRHI(m_format);
    td.isRenderTarget = (m_usage & D3DUSAGE_RENDERTARGET) != 0;
    td.isDynamic = (m_usage & D3DUSAGE_DYNAMIC) != 0;
    td.debugName = m_debugName;

    const TextureHandle newHandle = backend->CreateTexture(td);
    if (newHandle == 0) {
        return false;
    }

    if (m_handle != 0) {
        backend->DestroyTexture(m_handle);
    }
    m_handle = newHandle;

    if (m_hasOriginalData) {
        for (UINT i = 0; i < static_cast<UINT>(m_surfaces.size()); ++i) {
            const auto* surf = m_surfaces[i].get();
            backend->UpdateTextureMip(m_handle, i, surf->GetStagingData().data(), surf->GetRowPitch());
        }
    }

    m_isOverridden = false;
    m_overrideFilePath.clear();
    TextureOverrideManager::Get().OnOverrideDestroyed();
    m_device->SyncBoundTextureHandles();
    return true;
}

void ProxyTexture9::RefreshOverrideState() {
    if (m_debugName.empty() || m_pool == D3DPOOL_SYSTEMMEM || m_pool == D3DPOOL_SCRATCH) {
        return;
    }
    if (!m_deviceAlive || !m_deviceAlive->load(std::memory_order_acquire) || !m_device) {
        return;
    }
    if ((m_usage & D3DUSAGE_RENDERTARGET) != 0 || (m_usage & D3DUSAGE_DYNAMIC) != 0) {
        return;
    }

    const std::string targetPath = TextureOverrideManager::Get().ResolveOverridePath(m_debugName);
    if (targetPath.empty()) {
        if (m_isOverridden) {
            RestoreOriginalTexture();
        }
    } else if (!m_isOverridden || m_overrideFilePath != targetPath) {
        TryApplyOverride(true);
    }
}

void ProxyTexture9::RequestRefreshAllOverrides() {
    g_pendingOverrideRefresh.store(true, std::memory_order_release);
}

void ProxyTexture9::ProcessPendingRefresh() {
    if (!g_pendingOverrideRefresh.exchange(false, std::memory_order_acq_rel)) {
        return;
    }

    std::vector<ProxyTexture9*> snapshot;
    {
        std::lock_guard<std::mutex> lock(g_liveTexMutex);
        snapshot.reserve(g_liveGpuTextures.size());
        for (ProxyTexture9* tex : g_liveGpuTextures) {
            snapshot.push_back(tex);
        }
    }

    uint32_t activeCount = 0;
    for (ProxyTexture9* tex : snapshot) {
        tex->RefreshOverrideState();
        if (tex->IsOverridden()) {
            ++activeCount;
        }
    }

    SW_LOG_INFO("TextureOverride: live refresh applied (%u overridden / %zu active GPU textures)",
                activeCount, snapshot.size());
}

void ProxyTexture9::UploadMip(UINT level) {
    m_hasOriginalData = true;
    if (m_isOverridden) {
        return;
    }
    if (m_handle == 0 || level >= m_surfaces.size() ||
        !m_deviceAlive || !m_deviceAlive->load(std::memory_order_acquire) ||
        !m_device || !m_device->GetBackend()) {
        return;
    }
    const auto* surf = m_surfaces[level].get();
    m_device->GetBackend()->UpdateTextureMip(m_handle, level, surf->GetStagingData().data(), surf->GetRowPitch());
}

void ProxyTexture9::CopyAllMipsFrom(const ProxyTexture9* src) {
    if (!src) return;
    bool namePropagated = false;
    if (!src->m_debugName.empty() && m_debugName.empty()) {
        m_debugName = src->m_debugName;
        m_isUI = src->m_isUI;
        namePropagated = true;
    }
    if (!m_isOverridden && !m_debugName.empty() &&
        m_pool != D3DPOOL_SYSTEMMEM && m_pool != D3DPOOL_SCRATCH) {
        TryApplyOverride(false);
    }

    UINT count = static_cast<UINT>(std::min(m_surfaces.size(), src->m_surfaces.size()));
    if (count > 0) {
        m_hasOriginalData = true;
    }
    for (UINT i = 0; i < count; ++i) {
        m_surfaces[i]->CopyFromSurface(src->m_surfaces[i].get());
        if (!m_isOverridden) {
            UploadMip(i);
        }
    }
    if (!m_isOverridden && namePropagated && m_handle != 0 &&
        m_deviceAlive && m_deviceAlive->load(std::memory_order_acquire) &&
        m_device && m_device->GetBackend()) {
        m_device->GetBackend()->SetTextureDebugName(m_handle, m_debugName.c_str());
    }
}

} // namespace sw
