#include "ProxyDevice9.h"
#include "ProxyD3D9.h"
#include "../config/Config.h"
#include "../config/Logger.h"
#include "../hooks/EngineHooks.h"
#include "../ui/DebugOverlay.h"

#include <cstring>
#include <float.h>

namespace sw {

namespace {

PrimitiveType ToRHIPrim(D3DPRIMITIVETYPE pt) {
    return static_cast<PrimitiveType>(pt);
}

uint32_t CalcVertexCount(D3DPRIMITIVETYPE pt, UINT primCount) {
    switch (pt) {
    case D3DPT_POINTLIST:     return primCount;
    case D3DPT_LINELIST:      return primCount * 2;
    case D3DPT_LINESTRIP:     return primCount + 1;
    case D3DPT_TRIANGLELIST:  return primCount * 3;
    case D3DPT_TRIANGLESTRIP: return primCount + 2;
    case D3DPT_TRIANGLEFAN:   return primCount + 2;
    default:                  return 0;
    }
}

uint32_t CalcIndexCount(D3DPRIMITIVETYPE pt, UINT primCount) {
    return CalcVertexCount(pt, primCount);
}

} // namespace

ProxyDevice9::ProxyDevice9(ProxyD3D9* d3d9, std::unique_ptr<IRenderBackend> backend, HWND hwnd, DWORD behaviorFlags, unsigned int origFpuCw, const D3DPRESENT_PARAMETERS& pp)
    : m_d3d9(d3d9), m_backend(std::move(backend)), m_hwnd(hwnd), m_behaviorFlags(behaviorFlags), m_origFpuCw(origFpuCw), m_pp(pp) {
    if (m_d3d9) m_d3d9->AddRef();

    m_backBuffer = new ProxySurface9(this, nullptr, 0, pp.BackBufferWidth, pp.BackBufferHeight,
                                     pp.BackBufferFormat == D3DFMT_UNKNOWN ? D3DFMT_X8R8G8B8 : pp.BackBufferFormat,
                                     D3DPOOL_DEFAULT, D3DUSAGE_RENDERTARGET);
    m_renderTarget = m_backBuffer;
    m_renderTarget->AddRef();

    InitDefaultFFPState();

    if (Config::Get().enableOverlay) {
        m_overlay = std::make_unique<DebugOverlay>();
        m_overlay->Init(m_hwnd, m_backend.get());
    }

    ApplyD3D9FPUState();
    const unsigned int cw = _control87(0, 0);
    SW_LOG_INFO("ProxyDevice9 FPU preserved: BehaviorFlags=0x%08X restoredCW=0x%08X", m_behaviorFlags, cw);
}

void ProxyDevice9::ApplyD3D9FPUState() {
    _control87(m_origFpuCw, _MCW_PC | _MCW_RC | _MCW_EM);
}

ProxyDevice9::~ProxyDevice9() {
    if (m_overlay) {
        m_overlay->Shutdown();
        m_overlay.reset();
    }
    if (m_streamVB) { m_streamVB->Release(); m_streamVB = nullptr; }
    if (m_indexBuffer) { m_indexBuffer->Release(); m_indexBuffer = nullptr; }
    for (auto*& t : m_boundTexPtrs) {
        if (t) { t->Release(); t = nullptr; }
    }
    if (m_depthStencil) { m_depthStencil->Release(); m_depthStencil = nullptr; }
    if (m_renderTarget) { m_renderTarget->Release(); m_renderTarget = nullptr; }
    if (m_backBuffer) { m_backBuffer->Release(); m_backBuffer = nullptr; }

    if (m_alive) {
        m_alive->store(false, std::memory_order_release);
    }

    if (m_backend) {
        m_backend->Shutdown();
        m_backend.reset();
    }
    if (m_d3d9) {
        m_d3d9->Release();
        m_d3d9 = nullptr;
    }
}

void ProxyDevice9::InitDefaultFFPState() {
    m_ffp = FFPState{};
    m_ffp.viewport = {0.f, 0.f, static_cast<float>(m_pp.BackBufferWidth), static_cast<float>(m_pp.BackBufferHeight), 0.f, 1.f};
    m_ffp.scissorRect = {0, 0, static_cast<int32_t>(m_pp.BackBufferWidth), static_cast<int32_t>(m_pp.BackBufferHeight)};

    // Stage 0 defaults: MODULATE(TEXTURE, CURRENT), Stage 1 defaults: DISABLE
    m_ffp.tss[0] = {D3DTOP_MODULATE, D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_SELECTARG1, D3DTA_TEXTURE, D3DTA_CURRENT, 0, 0};
    m_ffp.tss[1] = {D3DTOP_DISABLE,  D3DTA_TEXTURE, D3DTA_CURRENT, D3DTOP_DISABLE,    D3DTA_TEXTURE, D3DTA_CURRENT, 1, 0};

    m_renderStates.fill(0);
    m_renderStates[D3DRS_ZENABLE]          = D3DZB_TRUE;
    m_renderStates[D3DRS_FILLMODE]         = D3DFILL_SOLID;
    m_renderStates[D3DRS_ZWRITEENABLE]     = TRUE;
    m_renderStates[D3DRS_ALPHATESTENABLE]  = FALSE;
    m_renderStates[D3DRS_SRCBLEND]         = D3DBLEND_ONE;
    m_renderStates[D3DRS_DESTBLEND]        = D3DBLEND_ZERO;
    m_renderStates[D3DRS_CULLMODE]         = D3DCULL_CCW;
    m_renderStates[D3DRS_ZFUNC]            = D3DCMP_LESSEQUAL;
    m_renderStates[D3DRS_ALPHAREF]         = 0;
    m_renderStates[D3DRS_ALPHAFUNC]        = D3DCMP_ALWAYS;
    m_renderStates[D3DRS_ALPHABLENDENABLE] = FALSE;
    m_renderStates[D3DRS_FOGENABLE]        = FALSE;
    m_renderStates[D3DRS_SPECULARENABLE]   = FALSE;
    m_renderStates[D3DRS_FOGTABLEMODE]     = D3DFOG_NONE;
    m_renderStates[D3DRS_COLORVERTEX]      = TRUE;
    m_renderStates[D3DRS_LIGHTING]         = TRUE;
    m_renderStates[D3DRS_TEXTUREFACTOR]    = 0xFFFFFFFF;
    m_renderStates[D3DRS_COLORWRITEENABLE] = 0x0F;
    m_renderStates[D3DRS_BLENDOP]          = D3DBLENDOP_ADD;
}

uint32_t ProxyDevice9::ComputeStrideFromFVF(DWORD fvf) const {
    uint32_t s = 0;
    const uint32_t posMask = fvf & D3DFVF_POSITION_MASK;
    if (posMask == D3DFVF_XYZRHW) s += 16;
    else if (posMask == D3DFVF_XYZ) s += 12;
    else if (posMask >= D3DFVF_XYZB1 && posMask <= D3DFVF_XYZB5) {
        s += 12 + (((posMask - D3DFVF_XYZB1) >> 1) + 1) * 4;
    }
    if (fvf & D3DFVF_NORMAL)   s += 12;
    if (fvf & D3DFVF_PSIZE)    s += 4;
    if (fvf & D3DFVF_DIFFUSE)  s += 4;
    if (fvf & D3DFVF_SPECULAR) s += 4;
    const uint32_t tc = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    for (uint32_t i = 0; i < tc; ++i) {
        uint32_t bits = (fvf >> (16 + i * 2)) & 0x3u;
        s += (bits == 1) ? 12 : (bits == 2 ? 16 : (bits == 3 ? 4 : 8));
    }
    return s;
}

RenderPass ProxyDevice9::ClassifyCurrentPass() const {
    if ((m_ffp.fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW) {
        return RenderPass::UI;
    }
    if (m_boundTexPtrs[0] && m_boundTexPtrs[0]->IsUIName()) {
        return RenderPass::UI;
    }
    return RenderPass::Scene3D;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::QueryInterface(REFIID riid, void** ppvObj) {
    if (!ppvObj) return E_POINTER;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IDirect3DDevice9)) {
        AddRef();
        *ppvObj = this;
        return S_OK;
    }
    *ppvObj = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE ProxyDevice9::AddRef() { return ++m_refCount; }

ULONG STDMETHODCALLTYPE ProxyDevice9::Release() {
    ULONG r = --m_refCount;
    if (r == 0) delete this;
    return r;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::TestCooperativeLevel() { return D3D_OK; }
UINT    STDMETHODCALLTYPE ProxyDevice9::GetAvailableTextureMem() { return 512u * 1024u * 1024u; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::EvictManagedResources() { return D3D_OK; }

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetDirect3D(IDirect3D9** ppD3D9) {
    if (!ppD3D9) return D3DERR_INVALIDCALL;
    *ppD3D9 = m_d3d9;
    if (m_d3d9) m_d3d9->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetDeviceCaps(D3DCAPS9* pCaps) {
    if (!pCaps) return D3DERR_INVALIDCALL;
    ProxyD3D9::FillDefaultCaps(pCaps);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetDisplayMode(UINT, D3DDISPLAYMODE* pMode) {
    if (!pMode) return D3DERR_INVALIDCALL;
    pMode->Width = m_pp.BackBufferWidth;
    pMode->Height = m_pp.BackBufferHeight;
    pMode->RefreshRate = 60;
    pMode->Format = (m_pp.BackBufferFormat == D3DFMT_UNKNOWN) ? D3DFMT_X8R8G8B8 : m_pp.BackBufferFormat;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetCreationParameters(D3DDEVICE_CREATION_PARAMETERS* pParameters) {
    if (!pParameters) return D3DERR_INVALIDCALL;
    pParameters->AdapterOrdinal = 0;
    pParameters->DeviceType = D3DDEVTYPE_HAL;
    pParameters->hFocusWindow = m_hwnd;
    pParameters->BehaviorFlags = m_behaviorFlags ? m_behaviorFlags : D3DCREATE_HARDWARE_VERTEXPROCESSING;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetCursorProperties(UINT, UINT, IDirect3DSurface9*) { return D3D_OK; }
void    STDMETHODCALLTYPE ProxyDevice9::SetCursorPosition(int, int, DWORD) {}
BOOL    STDMETHODCALLTYPE ProxyDevice9::ShowCursor(BOOL) { return TRUE; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::CreateAdditionalSwapChain(D3DPRESENT_PARAMETERS*, IDirect3DSwapChain9**) { return D3DERR_NOTAVAILABLE; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetSwapChain(UINT, IDirect3DSwapChain9**) { return D3DERR_NOTAVAILABLE; }
UINT    STDMETHODCALLTYPE ProxyDevice9::GetNumberOfSwapChains() { return 1; }

HRESULT STDMETHODCALLTYPE ProxyDevice9::Reset(D3DPRESENT_PARAMETERS* pPP) {
    if (!pPP) return D3DERR_INVALIDCALL;
    uint32_t physW = 0, physH = 0;
    uint32_t virtW = 0, virtH = 0;
    bool useBorderless = false;
    Config::ComputeResolutions(m_hwnd,
                               pPP->BackBufferWidth,
                               pPP->BackBufferHeight,
                               pPP->Windowed != FALSE,
                               physW, physH,
                               virtW, virtH,
                               useBorderless);

    pPP->BackBufferWidth  = virtW;
    pPP->BackBufferHeight = virtH;
    pPP->Windowed = useBorderless ? FALSE : TRUE;
    m_pp = *pPP;
    EngineHooks::SetActiveDisplayState(physW, physH, useBorderless);
    if (m_backBuffer) {
        m_backBuffer->SetSize(virtW, virtH);
    }

    SW_LOG_INFO("IDirect3DDevice9::Reset render=%ux%u virtual=%ux%u borderless=%d",
                physW, physH, virtW, virtH, useBorderless ? 1 : 0);

    if (m_backend) {
        m_backend->Resize(physW, physH, virtW, virtH, !useBorderless);
    }
    m_ffp.viewport = {0.f, 0.f, static_cast<float>(virtW), static_cast<float>(virtH), 0.f, 1.f};
    m_ffp.scissorRect = {0, 0, static_cast<int32_t>(virtW), static_cast<int32_t>(virtH)};
    ApplyD3D9FPUState();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::Present(const RECT*, const RECT*, HWND, const RGNDATA*) {
    if (m_backend) {
        m_backend->EndFrameAndPresent([this]() {
            if (m_overlay) {
                m_overlay->Render();
            }
        });
    }
    m_frameStarted = false;
    ProxyTexture9::ProcessPendingRefresh();
    ApplyD3D9FPUState();
    EngineHooks::ProcessPendingDisplayReapply(m_hwnd);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetBackBuffer(UINT, UINT, D3DBACKBUFFER_TYPE, IDirect3DSurface9** ppBackBuffer) {
    if (!ppBackBuffer) return D3DERR_INVALIDCALL;
    *ppBackBuffer = m_backBuffer;
    if (m_backBuffer) m_backBuffer->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetRasterStatus(UINT, D3DRASTER_STATUS* pRasterStatus) {
    if (!pRasterStatus) return D3DERR_INVALIDCALL;
    pRasterStatus->InVBlank = FALSE;
    pRasterStatus->ScanLine = 0;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetDialogBoxMode(BOOL) { return D3D_OK; }
void    STDMETHODCALLTYPE ProxyDevice9::SetGammaRamp(UINT, DWORD, const D3DGAMMARAMP*) {}
void    STDMETHODCALLTYPE ProxyDevice9::GetGammaRamp(UINT, D3DGAMMARAMP* pRamp) {
    if (!pRamp) return;
    for (int i = 0; i < 256; ++i) {
        WORD v = static_cast<WORD>(i << 8);
        pRamp->red[i] = pRamp->green[i] = pRamp->blue[i] = v;
    }
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::CreateTexture(UINT Width, UINT Height, UINT Levels, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DTexture9** ppTexture, HANDLE*) {
    if (!ppTexture) return D3DERR_INVALIDCALL;
    std::string dbgName = EngineHooks::GetCurrentLoadingTexturePath();
    *ppTexture = new ProxyTexture9(this, Width, Height, Levels, Usage, Format, Pool, dbgName);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::CreateVolumeTexture(UINT, UINT, UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DVolumeTexture9**, HANDLE*) {
    Logger::LogOnce("CreateVolumeTexture", LogLevel::Info, "Unimplemented CreateVolumeTexture called");
    return D3DERR_NOTAVAILABLE;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::CreateCubeTexture(UINT, UINT, DWORD, D3DFORMAT, D3DPOOL, IDirect3DCubeTexture9**, HANDLE*) {
    Logger::LogOnce("CreateCubeTexture", LogLevel::Info, "Unimplemented CreateCubeTexture called");
    return D3DERR_NOTAVAILABLE;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::CreateVertexBuffer(UINT Length, DWORD Usage, DWORD FVF, D3DPOOL Pool, IDirect3DVertexBuffer9** ppVertexBuffer, HANDLE*) {
    if (!ppVertexBuffer) return D3DERR_INVALIDCALL;
    *ppVertexBuffer = new ProxyVertexBuffer9(this, Length, Usage, FVF, Pool);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::CreateIndexBuffer(UINT Length, DWORD Usage, D3DFORMAT Format, D3DPOOL Pool, IDirect3DIndexBuffer9** ppIndexBuffer, HANDLE*) {
    if (!ppIndexBuffer) return D3DERR_INVALIDCALL;
    *ppIndexBuffer = new ProxyIndexBuffer9(this, Length, Usage, Format, Pool);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::CreateRenderTarget(UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE, DWORD, BOOL, IDirect3DSurface9** ppSurface, HANDLE*) {
    if (!ppSurface) return D3DERR_INVALIDCALL;
    *ppSurface = new ProxySurface9(this, nullptr, 0, Width, Height, Format, D3DPOOL_DEFAULT, D3DUSAGE_RENDERTARGET);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::CreateDepthStencilSurface(UINT Width, UINT Height, D3DFORMAT Format, D3DMULTISAMPLE_TYPE, DWORD, BOOL, IDirect3DSurface9** ppSurface, HANDLE*) {
    if (!ppSurface) return D3DERR_INVALIDCALL;
    *ppSurface = new ProxySurface9(this, nullptr, 0, Width, Height, Format, D3DPOOL_DEFAULT, D3DUSAGE_DEPTHSTENCIL);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::UpdateSurface(IDirect3DSurface9* pSrc, const RECT*, IDirect3DSurface9* pDst, const POINT*) {
    if (!pSrc || !pDst) return D3DERR_INVALIDCALL;
    auto* s = static_cast<ProxySurface9*>(pSrc);
    auto* d = static_cast<ProxySurface9*>(pDst);
    d->CopyFromSurface(s);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::UpdateTexture(IDirect3DBaseTexture9* pSrc, IDirect3DBaseTexture9* pDst) {
    if (!pSrc || !pDst) return D3DERR_INVALIDCALL;
    if (pSrc->GetType() == D3DRTYPE_TEXTURE && pDst->GetType() == D3DRTYPE_TEXTURE) {
        auto* srcTex = static_cast<ProxyTexture9*>(pSrc);
        auto* dstTex = static_cast<ProxyTexture9*>(pDst);
        dstTex->CopyAllMipsFrom(srcTex);
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetRenderTargetData(IDirect3DSurface9*, IDirect3DSurface9*) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetFrontBufferData(UINT, IDirect3DSurface9*) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::StretchRect(IDirect3DSurface9*, const RECT*, IDirect3DSurface9*, const RECT*, D3DTEXTUREFILTERTYPE) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::ColorFill(IDirect3DSurface9*, const RECT*, D3DCOLOR) { return D3D_OK; }

HRESULT STDMETHODCALLTYPE ProxyDevice9::CreateOffscreenPlainSurface(UINT Width, UINT Height, D3DFORMAT Format, D3DPOOL Pool, IDirect3DSurface9** ppSurface, HANDLE*) {
    if (!ppSurface) return D3DERR_INVALIDCALL;
    *ppSurface = new ProxySurface9(this, nullptr, 0, Width, Height, Format, Pool, 0);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetRenderTarget(DWORD RenderTargetIndex, IDirect3DSurface9* pRenderTarget) {
    if (RenderTargetIndex != 0) return D3D_OK;
    if (m_renderTarget) m_renderTarget->Release();
    m_renderTarget = static_cast<ProxySurface9*>(pRenderTarget);
    if (m_renderTarget) m_renderTarget->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetRenderTarget(DWORD RenderTargetIndex, IDirect3DSurface9** ppRenderTarget) {
    if (!ppRenderTarget || RenderTargetIndex != 0) return D3DERR_INVALIDCALL;
    *ppRenderTarget = m_renderTarget;
    if (m_renderTarget) m_renderTarget->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetDepthStencilSurface(IDirect3DSurface9* pNewZStencil) {
    if (m_depthStencil) m_depthStencil->Release();
    m_depthStencil = static_cast<ProxySurface9*>(pNewZStencil);
    if (m_depthStencil) m_depthStencil->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetDepthStencilSurface(IDirect3DSurface9** ppZStencilSurface) {
    if (!ppZStencilSurface) return D3DERR_INVALIDCALL;
    *ppZStencilSurface = m_depthStencil;
    if (m_depthStencil) m_depthStencil->AddRef();
    return m_depthStencil ? D3D_OK : D3DERR_NOTFOUND;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::BeginScene() {
    if (!m_frameStarted && m_backend) {
        EngineHooks::UpdateSmoothCursor(m_pp.BackBufferWidth, m_pp.BackBufferHeight);
        m_backend->BeginFrame();
        m_frameStarted = true;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::EndScene() { return D3D_OK; }

HRESULT STDMETHODCALLTYPE ProxyDevice9::Clear(DWORD, const D3DRECT*, DWORD Flags, D3DCOLOR Color, float Z, DWORD Stencil) {
    if (m_backend) {
        m_backend->Clear((Flags & D3DCLEAR_TARGET) != 0,
                         (Flags & D3DCLEAR_ZBUFFER) != 0,
                         (Flags & D3DCLEAR_STENCIL) != 0,
                         Color, Z, Stencil);
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetTransform(D3DTRANSFORMSTATETYPE State, const D3DMATRIX* pMatrix) {
    if (!pMatrix) return D3DERR_INVALIDCALL;
    Matrix4x4 mat{};
    std::memcpy(&mat, pMatrix, sizeof(mat));
    if (State == D3DTS_WORLD) m_ffp.world = mat;
    else if (State == D3DTS_VIEW) m_ffp.view = mat;
    else if (State == D3DTS_PROJECTION) m_ffp.proj = mat;
    else if (State == D3DTS_TEXTURE0) m_ffp.texTransform[0] = mat;
    else if (State == D3DTS_TEXTURE1) m_ffp.texTransform[1] = mat;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetTransform(D3DTRANSFORMSTATETYPE State, D3DMATRIX* pMatrix) {
    if (!pMatrix) return D3DERR_INVALIDCALL;
    if (State == D3DTS_WORLD) std::memcpy(pMatrix, &m_ffp.world, sizeof(Matrix4x4));
    else if (State == D3DTS_VIEW) std::memcpy(pMatrix, &m_ffp.view, sizeof(Matrix4x4));
    else if (State == D3DTS_PROJECTION) std::memcpy(pMatrix, &m_ffp.proj, sizeof(Matrix4x4));
    else if (State == D3DTS_TEXTURE0) std::memcpy(pMatrix, &m_ffp.texTransform[0], sizeof(Matrix4x4));
    else if (State == D3DTS_TEXTURE1) std::memcpy(pMatrix, &m_ffp.texTransform[1], sizeof(Matrix4x4));
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::MultiplyTransform(D3DTRANSFORMSTATETYPE State, const D3DMATRIX* pMatrix) {
    if (!pMatrix) return D3DERR_INVALIDCALL;
    D3DMATRIX cur{};
    GetTransform(State, &cur);
    D3DMATRIX res{};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            res.m[i][j] = pMatrix->m[i][0] * cur.m[0][j] +
                          pMatrix->m[i][1] * cur.m[1][j] +
                          pMatrix->m[i][2] * cur.m[2][j] +
                          pMatrix->m[i][3] * cur.m[3][j];
        }
    }
    return SetTransform(State, &res);
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetViewport(const D3DVIEWPORT9* pViewport) {
    if (!pViewport) return D3DERR_INVALIDCALL;
    m_ffp.viewport = {
        static_cast<float>(pViewport->X),
        static_cast<float>(pViewport->Y),
        static_cast<float>(pViewport->Width),
        static_cast<float>(pViewport->Height),
        pViewport->MinZ,
        pViewport->MaxZ
    };
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetViewport(D3DVIEWPORT9* pViewport) {
    if (!pViewport) return D3DERR_INVALIDCALL;
    pViewport->X = static_cast<DWORD>(m_ffp.viewport.x);
    pViewport->Y = static_cast<DWORD>(m_ffp.viewport.y);
    pViewport->Width = static_cast<DWORD>(m_ffp.viewport.width);
    pViewport->Height = static_cast<DWORD>(m_ffp.viewport.height);
    pViewport->MinZ = m_ffp.viewport.minZ;
    pViewport->MaxZ = m_ffp.viewport.maxZ;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetMaterial(const D3DMATERIAL9* pMat) {
    if (!pMat) return D3DERR_INVALIDCALL;
    m_ffp.material.diffuse  = {pMat->Diffuse.r,  pMat->Diffuse.g,  pMat->Diffuse.b,  pMat->Diffuse.a};
    m_ffp.material.ambient  = {pMat->Ambient.r,  pMat->Ambient.g,  pMat->Ambient.b,  pMat->Ambient.a};
    m_ffp.material.specular = {pMat->Specular.r, pMat->Specular.g, pMat->Specular.b, pMat->Specular.a};
    m_ffp.material.emissive = {pMat->Emissive.r, pMat->Emissive.g, pMat->Emissive.b, pMat->Emissive.a};
    m_ffp.material.power    = pMat->Power;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetMaterial(D3DMATERIAL9* pMat) {
    if (!pMat) return D3DERR_INVALIDCALL;
    pMat->Diffuse  = {m_ffp.material.diffuse.x,  m_ffp.material.diffuse.y,  m_ffp.material.diffuse.z,  m_ffp.material.diffuse.w};
    pMat->Ambient  = {m_ffp.material.ambient.x,  m_ffp.material.ambient.y,  m_ffp.material.ambient.z,  m_ffp.material.ambient.w};
    pMat->Specular = {m_ffp.material.specular.x, m_ffp.material.specular.y, m_ffp.material.specular.z, m_ffp.material.specular.w};
    pMat->Emissive = {m_ffp.material.emissive.x, m_ffp.material.emissive.y, m_ffp.material.emissive.z, m_ffp.material.emissive.w};
    pMat->Power    = m_ffp.material.power;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetLight(DWORD Index, const D3DLIGHT9* pLight) {
    if (Index >= 8 || !pLight) return D3DERR_INVALIDCALL;
    auto& dst = m_ffp.lights[Index];
    dst.type      = static_cast<uint32_t>(pLight->Type);
    dst.diffuse   = {pLight->Diffuse.r,  pLight->Diffuse.g,  pLight->Diffuse.b,  pLight->Diffuse.a};
    dst.specular  = {pLight->Specular.r, pLight->Specular.g, pLight->Specular.b, pLight->Specular.a};
    dst.ambient   = {pLight->Ambient.r,  pLight->Ambient.g,  pLight->Ambient.b,  pLight->Ambient.a};
    dst.position  = {pLight->Position.x, pLight->Position.y, pLight->Position.z, 1.0f};
    dst.direction = {pLight->Direction.x, pLight->Direction.y, pLight->Direction.z, 0.0f};
    dst.range     = pLight->Range;
    dst.falloff   = pLight->Falloff;
    dst.atten0    = pLight->Attenuation0;
    dst.atten1    = pLight->Attenuation1;
    dst.atten2    = pLight->Attenuation2;
    dst.theta     = pLight->Theta;
    dst.phi       = pLight->Phi;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetLight(DWORD Index, D3DLIGHT9* pLight) {
    if (Index >= 8 || !pLight) return D3DERR_INVALIDCALL;
    const auto& src = m_ffp.lights[Index];
    pLight->Type = static_cast<D3DLIGHTTYPE>(src.type);
    pLight->Diffuse  = {src.diffuse.x,  src.diffuse.y,  src.diffuse.z,  src.diffuse.w};
    pLight->Specular = {src.specular.x, src.specular.y, src.specular.z, src.specular.w};
    pLight->Ambient  = {src.ambient.x,  src.ambient.y,  src.ambient.z,  src.ambient.w};
    pLight->Position  = {src.position.x,  src.position.y,  src.position.z};
    pLight->Direction = {src.direction.x, src.direction.y, src.direction.z};
    pLight->Range        = src.range;
    pLight->Falloff      = src.falloff;
    pLight->Attenuation0 = src.atten0;
    pLight->Attenuation1 = src.atten1;
    pLight->Attenuation2 = src.atten2;
    pLight->Theta        = src.theta;
    pLight->Phi          = src.phi;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::LightEnable(DWORD Index, BOOL Enable) {
    if (Index >= 8) return D3DERR_INVALIDCALL;
    m_ffp.lights[Index].enabled = (Enable != FALSE);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetLightEnable(DWORD Index, BOOL* pEnable) {
    if (Index >= 8 || !pEnable) return D3DERR_INVALIDCALL;
    *pEnable = m_ffp.lights[Index].enabled ? TRUE : FALSE;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetClipPlane(DWORD, const float*) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetClipPlane(DWORD, float*) { return D3D_OK; }

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetRenderState(D3DRENDERSTATETYPE State, DWORD Value) {
    if (static_cast<size_t>(State) < m_renderStates.size()) {
        m_renderStates[State] = Value;
    }

    auto asFloat = [](DWORD v) {
        float f = 0.f;
        std::memcpy(&f, &v, sizeof(f));
        return f;
    };

    switch (State) {
    case D3DRS_ZENABLE:          m_ffp.zEnable = (Value != D3DZB_FALSE); break;
    case D3DRS_FILLMODE:         m_ffp.fillMode = Value; break;
    case D3DRS_ZWRITEENABLE:     m_ffp.zWriteEnable = (Value != FALSE); break;
    case D3DRS_ALPHATESTENABLE:  m_ffp.alphaTestEnable = (Value != FALSE); break;
    case D3DRS_SRCBLEND:         m_ffp.srcBlend = Value; break;
    case D3DRS_DESTBLEND:        m_ffp.destBlend = Value; break;
    case D3DRS_CULLMODE:         m_ffp.cullMode = Value; break;
    case D3DRS_ZFUNC:            m_ffp.zFunc = Value; break;
    case D3DRS_ALPHAREF:         m_ffp.alphaRef = Value; break;
    case D3DRS_ALPHAFUNC:        m_ffp.alphaFunc = Value; break;
    case D3DRS_ALPHABLENDENABLE: m_ffp.alphaBlendEnable = (Value != FALSE); break;
    case D3DRS_FOGENABLE:        m_ffp.fogEnable = (Value != FALSE); break;
    case D3DRS_SPECULARENABLE:   m_ffp.specularEnable = (Value != FALSE); break;
    case D3DRS_FOGCOLOR:         m_ffp.fogColor = Value; break;
    case D3DRS_FOGTABLEMODE:
    case D3DRS_FOGVERTEXMODE:    m_ffp.fogMode = Value; break;
    case D3DRS_FOGSTART:         m_ffp.fogStart = asFloat(Value); break;
    case D3DRS_FOGEND:           m_ffp.fogEnd = asFloat(Value); break;
    case D3DRS_FOGDENSITY:       m_ffp.fogDensity = asFloat(Value); break;
    case D3DRS_AMBIENT:          m_ffp.ambientColor = Value; break;
    case D3DRS_COLORVERTEX:      m_ffp.colorVertex = (Value != FALSE); break;
    case D3DRS_LIGHTING:         m_ffp.lightingEnable = (Value != FALSE); break;
    case D3DRS_NORMALIZENORMALS: m_ffp.normalizeNormals = (Value != FALSE); break;
    case D3DRS_TEXTUREFACTOR:    m_ffp.textureFactor = Value; break;
    case D3DRS_COLORWRITEENABLE: m_ffp.colorWriteMask = Value & 0x0Fu; break;
    case D3DRS_BLENDOP:          m_ffp.blendOp = Value; break;
    case D3DRS_SCISSORTESTENABLE:m_ffp.scissorEnable = (Value != FALSE); break;
    default: break;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetRenderState(D3DRENDERSTATETYPE State, DWORD* pValue) {
    if (!pValue) return D3DERR_INVALIDCALL;
    if (static_cast<size_t>(State) < m_renderStates.size()) {
        *pValue = m_renderStates[State];
        return D3D_OK;
    }
    *pValue = 0;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::CreateStateBlock(D3DSTATEBLOCKTYPE, IDirect3DStateBlock9**) {
    Logger::LogOnce("CreateStateBlock", LogLevel::Info, "CreateStateBlock requested (not implemented)");
    return D3DERR_NOTAVAILABLE;
}
HRESULT STDMETHODCALLTYPE ProxyDevice9::BeginStateBlock() { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::EndStateBlock(IDirect3DStateBlock9**) { return D3DERR_NOTAVAILABLE; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::SetClipStatus(const D3DCLIPSTATUS9*) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetClipStatus(D3DCLIPSTATUS9*) { return D3D_OK; }

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetTexture(DWORD Stage, IDirect3DBaseTexture9** ppTexture) {
    if (!ppTexture || Stage >= 8) return D3DERR_INVALIDCALL;
    if (Stage < 2 && m_boundTexPtrs[Stage]) {
        *ppTexture = m_boundTexPtrs[Stage];
        m_boundTexPtrs[Stage]->AddRef();
    } else {
        *ppTexture = nullptr;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetTexture(DWORD Stage, IDirect3DBaseTexture9* pTexture) {
    if (Stage >= 2) return D3D_OK;
    if (m_boundTexPtrs[Stage]) {
        m_boundTexPtrs[Stage]->Release();
        m_boundTexPtrs[Stage] = nullptr;
    }
    if (pTexture && pTexture->GetType() == D3DRTYPE_TEXTURE) {
        auto* pt = static_cast<ProxyTexture9*>(pTexture);
        pt->AddRef();
        m_boundTexPtrs[Stage] = pt;
        m_ffp.boundTextures[Stage] = pt->GetHandle();
    } else {
        m_ffp.boundTextures[Stage] = 0;
    }
    return D3D_OK;
}

void ProxyDevice9::SyncBoundTextureHandles() {
    for (int i = 0; i < 2; ++i) {
        m_ffp.boundTextures[i] = m_boundTexPtrs[i] ? m_boundTexPtrs[i]->GetHandle() : 0;
    }
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetTextureStageState(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD* pValue) {
    if (!pValue || Stage >= 2) return D3DERR_INVALIDCALL;
    const auto& s = m_ffp.tss[Stage];
    switch (Type) {
    case D3DTSS_COLOROP:               *pValue = s.colorOp; break;
    case D3DTSS_COLORARG1:             *pValue = s.colorArg1; break;
    case D3DTSS_COLORARG2:             *pValue = s.colorArg2; break;
    case D3DTSS_ALPHAOP:               *pValue = s.alphaOp; break;
    case D3DTSS_ALPHAARG1:             *pValue = s.alphaArg1; break;
    case D3DTSS_ALPHAARG2:             *pValue = s.alphaArg2; break;
    case D3DTSS_TEXCOORDINDEX:         *pValue = s.texCoordIndex; break;
    case D3DTSS_TEXTURETRANSFORMFLAGS: *pValue = s.texTransformFlags; break;
    default: *pValue = 0; break;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetTextureStageState(DWORD Stage, D3DTEXTURESTAGESTATETYPE Type, DWORD Value) {
    if (Stage >= 2) return D3D_OK;
    auto& s = m_ffp.tss[Stage];
    switch (Type) {
    case D3DTSS_COLOROP:               s.colorOp = Value; break;
    case D3DTSS_COLORARG1:             s.colorArg1 = Value; break;
    case D3DTSS_COLORARG2:             s.colorArg2 = Value; break;
    case D3DTSS_ALPHAOP:               s.alphaOp = Value; break;
    case D3DTSS_ALPHAARG1:             s.alphaArg1 = Value; break;
    case D3DTSS_ALPHAARG2:             s.alphaArg2 = Value; break;
    case D3DTSS_TEXCOORDINDEX:         s.texCoordIndex = Value; break;
    case D3DTSS_TEXTURETRANSFORMFLAGS: s.texTransformFlags = Value; break;
    default: break;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetSamplerState(DWORD Sampler, D3DSAMPLERSTATETYPE Type, DWORD* pValue) {
    if (!pValue || Sampler >= 2) return D3DERR_INVALIDCALL;
    const auto& s = m_ffp.samplers[Sampler];
    switch (Type) {
    case D3DSAMP_ADDRESSU:      *pValue = s.addressU; break;
    case D3DSAMP_ADDRESSV:      *pValue = s.addressV; break;
    case D3DSAMP_MINFILTER:     *pValue = s.minFilter; break;
    case D3DSAMP_MAGFILTER:     *pValue = s.magFilter; break;
    case D3DSAMP_MIPFILTER:     *pValue = s.mipFilter; break;
    case D3DSAMP_MAXANISOTROPY: *pValue = s.maxAnisotropy; break;
    default: *pValue = 0; break;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetSamplerState(DWORD Sampler, D3DSAMPLERSTATETYPE Type, DWORD Value) {
    if (Sampler >= 2) return D3D_OK;
    auto& s = m_ffp.samplers[Sampler];
    switch (Type) {
    case D3DSAMP_ADDRESSU:      s.addressU = Value; break;
    case D3DSAMP_ADDRESSV:      s.addressV = Value; break;
    case D3DSAMP_MINFILTER:     s.minFilter = Value; break;
    case D3DSAMP_MAGFILTER:     s.magFilter = Value; break;
    case D3DSAMP_MIPFILTER:     s.mipFilter = Value; break;
    case D3DSAMP_MAXANISOTROPY: s.maxAnisotropy = Value; break;
    default: break;
    }
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::ValidateDevice(DWORD* pNumPasses) {
    if (pNumPasses) *pNumPasses = 1;
    return D3D_OK;
}
HRESULT STDMETHODCALLTYPE ProxyDevice9::SetPaletteEntries(UINT, const PALETTEENTRY*) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetPaletteEntries(UINT, PALETTEENTRY*) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::SetCurrentTexturePalette(UINT) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetCurrentTexturePalette(UINT* p) { if (p) *p = 0; return D3D_OK; }

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetScissorRect(const RECT* pRect) {
    if (!pRect) return D3DERR_INVALIDCALL;
    m_ffp.scissorRect = {pRect->left, pRect->top, pRect->right, pRect->bottom};
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetScissorRect(RECT* pRect) {
    if (!pRect) return D3DERR_INVALIDCALL;
    *pRect = {m_ffp.scissorRect.left, m_ffp.scissorRect.top, m_ffp.scissorRect.right, m_ffp.scissorRect.bottom};
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetSoftwareVertexProcessing(BOOL) { return D3D_OK; }
BOOL    STDMETHODCALLTYPE ProxyDevice9::GetSoftwareVertexProcessing() { return FALSE; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::SetNPatchMode(float) { return D3D_OK; }
float   STDMETHODCALLTYPE ProxyDevice9::GetNPatchMode() { return 0.0f; }

HRESULT STDMETHODCALLTYPE ProxyDevice9::DrawPrimitive(D3DPRIMITIVETYPE PrimitiveType, UINT StartVertex, UINT PrimitiveCount) {
    if (!m_backend || !m_streamVB || PrimitiveCount == 0) return D3D_OK;
    m_ffp.renderPass = ClassifyCurrentPass();
    m_ffp.vertexStride = m_streamStride ? m_streamStride : ComputeStrideFromFVF(m_ffp.fvf);
    uint32_t baseVertexOffset = (m_ffp.vertexStride > 0) ? (m_streamOffset / m_ffp.vertexStride) : 0;
    m_backend->Draw(ToRHIPrim(PrimitiveType), m_streamVB->GetHandle(), StartVertex + baseVertexOffset, PrimitiveCount, m_ffp);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::DrawIndexedPrimitive(D3DPRIMITIVETYPE PrimitiveType, INT BaseVertexIndex, UINT, UINT, UINT startIndex, UINT primCount) {
    if (!m_backend || !m_streamVB || !m_indexBuffer || primCount == 0) return D3D_OK;
    m_ffp.renderPass = ClassifyCurrentPass();
    m_ffp.vertexStride = m_streamStride ? m_streamStride : ComputeStrideFromFVF(m_ffp.fvf);
    INT effectiveBase = BaseVertexIndex + static_cast<INT>(m_ffp.vertexStride > 0 ? (m_streamOffset / m_ffp.vertexStride) : 0);
    m_backend->DrawIndexed(ToRHIPrim(PrimitiveType), m_streamVB->GetHandle(), m_indexBuffer->GetHandle(),
                           effectiveBase, startIndex, primCount, m_ffp);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::DrawPrimitiveUP(D3DPRIMITIVETYPE PrimitiveType, UINT PrimitiveCount, const void* pVertexStreamZeroData, UINT VertexStreamZeroStride) {
    if (!m_backend || !pVertexStreamZeroData || PrimitiveCount == 0) return D3D_OK;
    m_ffp.renderPass = ClassifyCurrentPass();
    m_ffp.vertexStride = VertexStreamZeroStride;
    uint32_t vcount = CalcVertexCount(PrimitiveType, PrimitiveCount);
    m_backend->DrawUser(ToRHIPrim(PrimitiveType), pVertexStreamZeroData, vcount, VertexStreamZeroStride,
                        nullptr, 0, false, m_ffp);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::DrawIndexedPrimitiveUP(D3DPRIMITIVETYPE PrimitiveType, UINT MinVertexIndex, UINT NumVertices, UINT PrimitiveCount, const void* pIndexData, D3DFORMAT IndexDataFormat, const void* pVertexStreamZeroData, UINT VertexStreamZeroStride) {
    if (!m_backend || !pVertexStreamZeroData || !pIndexData || PrimitiveCount == 0) return D3D_OK;
    m_ffp.renderPass = ClassifyCurrentPass();
    m_ffp.vertexStride = VertexStreamZeroStride;
    uint32_t icount = CalcIndexCount(PrimitiveType, PrimitiveCount);
    uint32_t vcount = MinVertexIndex + NumVertices;
    m_backend->DrawUser(ToRHIPrim(PrimitiveType), pVertexStreamZeroData, vcount, VertexStreamZeroStride,
                        pIndexData, icount, IndexDataFormat == D3DFMT_INDEX32, m_ffp);
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::ProcessVertices(UINT, UINT, UINT, IDirect3DVertexBuffer9*, IDirect3DVertexDeclaration9*, DWORD) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::CreateVertexDeclaration(const D3DVERTEXELEMENT9*, IDirect3DVertexDeclaration9**) { return D3DERR_NOTAVAILABLE; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::SetVertexDeclaration(IDirect3DVertexDeclaration9*) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetVertexDeclaration(IDirect3DVertexDeclaration9** ppDecl) { if (ppDecl) *ppDecl = nullptr; return D3D_OK; }

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetFVF(DWORD FVF) {
    m_ffp.fvf = FVF;
    return D3D_OK;
}
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetFVF(DWORD* pFVF) {
    if (!pFVF) return D3DERR_INVALIDCALL;
    *pFVF = m_ffp.fvf;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::CreateVertexShader(const DWORD*, IDirect3DVertexShader9**) { return D3DERR_NOTAVAILABLE; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::SetVertexShader(IDirect3DVertexShader9*) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetVertexShader(IDirect3DVertexShader9** pp) { if (pp) *pp = nullptr; return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::SetVertexShaderConstantF(UINT, const float*, UINT) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetVertexShaderConstantF(UINT, float*, UINT) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::SetVertexShaderConstantI(UINT, const int*, UINT) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetVertexShaderConstantI(UINT, int*, UINT) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::SetVertexShaderConstantB(UINT, const BOOL*, UINT) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetVertexShaderConstantB(UINT, BOOL*, UINT) { return D3D_OK; }

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetStreamSource(UINT StreamNumber, IDirect3DVertexBuffer9* pStreamData, UINT OffsetInBytes, UINT Stride) {
    if (StreamNumber != 0) return D3D_OK;
    if (m_streamVB) m_streamVB->Release();
    m_streamVB = static_cast<ProxyVertexBuffer9*>(pStreamData);
    if (m_streamVB) m_streamVB->AddRef();
    m_streamOffset = OffsetInBytes;
    m_streamStride = Stride;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetStreamSource(UINT StreamNumber, IDirect3DVertexBuffer9** ppStreamData, UINT* pOffsetInBytes, UINT* pStride) {
    if (!ppStreamData || StreamNumber != 0) return D3DERR_INVALIDCALL;
    *ppStreamData = m_streamVB;
    if (m_streamVB) m_streamVB->AddRef();
    if (pOffsetInBytes) *pOffsetInBytes = m_streamOffset;
    if (pStride) *pStride = m_streamStride;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetStreamSourceFreq(UINT, UINT) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetStreamSourceFreq(UINT, UINT* p) { if (p) *p = 1; return D3D_OK; }

HRESULT STDMETHODCALLTYPE ProxyDevice9::SetIndices(IDirect3DIndexBuffer9* pIndexData) {
    if (m_indexBuffer) m_indexBuffer->Release();
    m_indexBuffer = static_cast<ProxyIndexBuffer9*>(pIndexData);
    if (m_indexBuffer) m_indexBuffer->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::GetIndices(IDirect3DIndexBuffer9** ppIndexData) {
    if (!ppIndexData) return D3DERR_INVALIDCALL;
    *ppIndexData = m_indexBuffer;
    if (m_indexBuffer) m_indexBuffer->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyDevice9::CreatePixelShader(const DWORD*, IDirect3DPixelShader9**) { return D3DERR_NOTAVAILABLE; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::SetPixelShader(IDirect3DPixelShader9*) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetPixelShader(IDirect3DPixelShader9** pp) { if (pp) *pp = nullptr; return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::SetPixelShaderConstantF(UINT, const float*, UINT) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetPixelShaderConstantF(UINT, float*, UINT) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::SetPixelShaderConstantI(UINT, const int*, UINT) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetPixelShaderConstantI(UINT, int*, UINT) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::SetPixelShaderConstantB(UINT, const BOOL*, UINT) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::GetPixelShaderConstantB(UINT, BOOL*, UINT) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::DrawRectPatch(UINT, const float*, const D3DRECTPATCH_INFO*) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::DrawTriPatch(UINT, const float*, const D3DTRIPATCH_INFO*) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::DeletePatch(UINT) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyDevice9::CreateQuery(D3DQUERYTYPE, IDirect3DQuery9**) { return D3DERR_NOTAVAILABLE; }

} // namespace sw
