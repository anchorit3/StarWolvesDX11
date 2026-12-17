#include "ProxyBuffers9.h"
#include "ProxyDevice9.h"

namespace sw {

// ============================================================================
// ProxyVertexBuffer9
// ============================================================================

ProxyVertexBuffer9::ProxyVertexBuffer9(ProxyDevice9* dev, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool)
    : m_device(dev), m_deviceAlive(dev ? dev->GetAliveFlag() : nullptr),
      m_length(length), m_usage(usage), m_fvf(fvf), m_pool(pool) {
    m_shadow.resize(length, 0);
    if (m_deviceAlive && m_deviceAlive->load(std::memory_order_acquire) && m_device && m_device->GetBackend()) {
        BufferDesc bd{};
        bd.sizeBytes = length;
        bd.isIndex = false;
        bd.isDynamic = (usage & D3DUSAGE_DYNAMIC) != 0;
        m_handle = m_device->GetBackend()->CreateBuffer(bd, nullptr);
    }
}

ProxyVertexBuffer9::~ProxyVertexBuffer9() {
    if (m_deviceAlive && m_deviceAlive->load(std::memory_order_acquire) &&
        m_device && m_device->GetBackend() && m_handle != 0) {
        m_device->GetBackend()->DestroyBuffer(m_handle);
    }
    m_handle = 0;
}

HRESULT STDMETHODCALLTYPE ProxyVertexBuffer9::QueryInterface(REFIID riid, void** ppvObj) {
    if (!ppvObj) return E_POINTER;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IDirect3DResource9) || riid == __uuidof(IDirect3DVertexBuffer9)) {
        AddRef();
        *ppvObj = this;
        return S_OK;
    }
    *ppvObj = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE ProxyVertexBuffer9::AddRef() {
    return ++m_refCount;
}

ULONG STDMETHODCALLTYPE ProxyVertexBuffer9::Release() {
    ULONG r = --m_refCount;
    if (r == 0) {
        delete this;
    }
    return r;
}

HRESULT STDMETHODCALLTYPE ProxyVertexBuffer9::GetDevice(IDirect3DDevice9** ppDevice) {
    if (!ppDevice) return D3DERR_INVALIDCALL;
    if (!m_deviceAlive || !m_deviceAlive->load(std::memory_order_acquire) || !m_device) {
        *ppDevice = nullptr;
        return D3DERR_INVALIDCALL;
    }
    *ppDevice = m_device;
    m_device->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyVertexBuffer9::SetPrivateData(REFGUID, const void*, DWORD, DWORD) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyVertexBuffer9::GetPrivateData(REFGUID, void*, DWORD*) { return D3DERR_NOTFOUND; }
HRESULT STDMETHODCALLTYPE ProxyVertexBuffer9::FreePrivateData(REFGUID) { return D3D_OK; }
DWORD   STDMETHODCALLTYPE ProxyVertexBuffer9::SetPriority(DWORD PriorityNew) { DWORD old = m_priority; m_priority = PriorityNew; return old; }
DWORD   STDMETHODCALLTYPE ProxyVertexBuffer9::GetPriority() { return m_priority; }
void    STDMETHODCALLTYPE ProxyVertexBuffer9::PreLoad() {}
D3DRESOURCETYPE STDMETHODCALLTYPE ProxyVertexBuffer9::GetType() { return D3DRTYPE_VERTEXBUFFER; }

HRESULT STDMETHODCALLTYPE ProxyVertexBuffer9::Lock(UINT OffsetToLock, UINT SizeToLock, void** ppbData, DWORD Flags) {
    if (!ppbData) return D3DERR_INVALIDCALL;
    if (OffsetToLock >= m_length) return D3DERR_INVALIDCALL;

    UINT actualSize = (SizeToLock == 0 && OffsetToLock == 0) ? m_length : SizeToLock;
    if (actualSize == 0 || OffsetToLock + actualSize > m_length) {
        actualSize = m_length - OffsetToLock;
    }

    m_lockOffset = OffsetToLock;
    m_lockSize = actualSize;
    m_locked = true;
    m_readOnlyLock = (Flags & D3DLOCK_READONLY) != 0;
    *ppbData = m_shadow.data() + OffsetToLock;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyVertexBuffer9::Unlock() {
    if (m_locked && !m_readOnlyLock && m_handle != 0 &&
        m_deviceAlive && m_deviceAlive->load(std::memory_order_acquire) &&
        m_device && m_device->GetBackend()) {
        if (m_usage & D3DUSAGE_DYNAMIC) {
            // Dynamic DX11 buffers use WRITE_DISCARD at offset 0 -> upload full shadow so partial locks never wipe prior vertices
            m_device->GetBackend()->UpdateBuffer(m_handle, 0, m_length, m_shadow.data());
        } else {
            m_device->GetBackend()->UpdateBuffer(m_handle, m_lockOffset, m_lockSize, m_shadow.data() + m_lockOffset);
        }
    }
    m_locked = false;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyVertexBuffer9::GetDesc(D3DVERTEXBUFFER_DESC* pDesc) {
    if (!pDesc) return D3DERR_INVALIDCALL;
    pDesc->Format = D3DFMT_VERTEXDATA;
    pDesc->Type = D3DRTYPE_VERTEXBUFFER;
    pDesc->Usage = m_usage;
    pDesc->Pool = m_pool;
    pDesc->Size = m_length;
    pDesc->FVF = m_fvf;
    return D3D_OK;
}

// ============================================================================
// ProxyIndexBuffer9
// ============================================================================

ProxyIndexBuffer9::ProxyIndexBuffer9(ProxyDevice9* dev, UINT length, DWORD usage, D3DFORMAT format, D3DPOOL pool)
    : m_device(dev), m_deviceAlive(dev ? dev->GetAliveFlag() : nullptr),
      m_length(length), m_usage(usage), m_format(format), m_pool(pool) {
    m_shadow.resize(length, 0);
    if (m_deviceAlive && m_deviceAlive->load(std::memory_order_acquire) && m_device && m_device->GetBackend()) {
        BufferDesc bd{};
        bd.sizeBytes = length;
        bd.isIndex = true;
        bd.isDynamic = (usage & D3DUSAGE_DYNAMIC) != 0;
        bd.index32Bit = (format == D3DFMT_INDEX32);
        m_handle = m_device->GetBackend()->CreateBuffer(bd, nullptr);
    }
}

ProxyIndexBuffer9::~ProxyIndexBuffer9() {
    if (m_deviceAlive && m_deviceAlive->load(std::memory_order_acquire) &&
        m_device && m_device->GetBackend() && m_handle != 0) {
        m_device->GetBackend()->DestroyBuffer(m_handle);
    }
    m_handle = 0;
}

HRESULT STDMETHODCALLTYPE ProxyIndexBuffer9::QueryInterface(REFIID riid, void** ppvObj) {
    if (!ppvObj) return E_POINTER;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IDirect3DResource9) || riid == __uuidof(IDirect3DIndexBuffer9)) {
        AddRef();
        *ppvObj = this;
        return S_OK;
    }
    *ppvObj = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE ProxyIndexBuffer9::AddRef() {
    return ++m_refCount;
}

ULONG STDMETHODCALLTYPE ProxyIndexBuffer9::Release() {
    ULONG r = --m_refCount;
    if (r == 0) {
        delete this;
    }
    return r;
}

HRESULT STDMETHODCALLTYPE ProxyIndexBuffer9::GetDevice(IDirect3DDevice9** ppDevice) {
    if (!ppDevice) return D3DERR_INVALIDCALL;
    if (!m_deviceAlive || !m_deviceAlive->load(std::memory_order_acquire) || !m_device) {
        *ppDevice = nullptr;
        return D3DERR_INVALIDCALL;
    }
    *ppDevice = m_device;
    m_device->AddRef();
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyIndexBuffer9::SetPrivateData(REFGUID, const void*, DWORD, DWORD) { return D3D_OK; }
HRESULT STDMETHODCALLTYPE ProxyIndexBuffer9::GetPrivateData(REFGUID, void*, DWORD*) { return D3DERR_NOTFOUND; }
HRESULT STDMETHODCALLTYPE ProxyIndexBuffer9::FreePrivateData(REFGUID) { return D3D_OK; }
DWORD   STDMETHODCALLTYPE ProxyIndexBuffer9::SetPriority(DWORD PriorityNew) { DWORD old = m_priority; m_priority = PriorityNew; return old; }
DWORD   STDMETHODCALLTYPE ProxyIndexBuffer9::GetPriority() { return m_priority; }
void    STDMETHODCALLTYPE ProxyIndexBuffer9::PreLoad() {}
D3DRESOURCETYPE STDMETHODCALLTYPE ProxyIndexBuffer9::GetType() { return D3DRTYPE_INDEXBUFFER; }

HRESULT STDMETHODCALLTYPE ProxyIndexBuffer9::Lock(UINT OffsetToLock, UINT SizeToLock, void** ppbData, DWORD Flags) {
    if (!ppbData) return D3DERR_INVALIDCALL;
    if (OffsetToLock >= m_length) return D3DERR_INVALIDCALL;

    UINT actualSize = (SizeToLock == 0 && OffsetToLock == 0) ? m_length : SizeToLock;
    if (actualSize == 0 || OffsetToLock + actualSize > m_length) {
        actualSize = m_length - OffsetToLock;
    }

    m_lockOffset = OffsetToLock;
    m_lockSize = actualSize;
    m_locked = true;
    m_readOnlyLock = (Flags & D3DLOCK_READONLY) != 0;
    *ppbData = m_shadow.data() + OffsetToLock;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyIndexBuffer9::Unlock() {
    if (m_locked && !m_readOnlyLock && m_handle != 0 &&
        m_deviceAlive && m_deviceAlive->load(std::memory_order_acquire) &&
        m_device && m_device->GetBackend()) {
        if (m_usage & D3DUSAGE_DYNAMIC) {
            m_device->GetBackend()->UpdateBuffer(m_handle, 0, m_length, m_shadow.data());
        } else {
            m_device->GetBackend()->UpdateBuffer(m_handle, m_lockOffset, m_lockSize, m_shadow.data() + m_lockOffset);
        }
    }
    m_locked = false;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyIndexBuffer9::GetDesc(D3DINDEXBUFFER_DESC* pDesc) {
    if (!pDesc) return D3DERR_INVALIDCALL;
    pDesc->Format = m_format;
    pDesc->Type = D3DRTYPE_INDEXBUFFER;
    pDesc->Usage = m_usage;
    pDesc->Pool = m_pool;
    pDesc->Size = m_length;
    return D3D_OK;
}

} // namespace sw
