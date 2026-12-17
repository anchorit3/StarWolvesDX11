#pragma once

#include "../rhi/IRenderBackend.h"
#include <d3d9.h>
#include <atomic>
#include <memory>
#include <vector>

namespace sw {

class ProxyDevice9;

class ProxyVertexBuffer9 final : public IDirect3DVertexBuffer9 {
public:
    ProxyVertexBuffer9(ProxyDevice9* dev, UINT length, DWORD usage, DWORD fvf, D3DPOOL pool);
    ~ProxyVertexBuffer9();

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObj) override;
    ULONG   STDMETHODCALLTYPE AddRef() override;
    ULONG   STDMETHODCALLTYPE Release() override;

    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9** ppDevice) override;
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID refguid, const void* pData, DWORD SizeOfData, DWORD Flags) override;
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID refguid, void* pData, DWORD* pSizeOfData) override;
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID refguid) override;
    DWORD   STDMETHODCALLTYPE SetPriority(DWORD PriorityNew) override;
    DWORD   STDMETHODCALLTYPE GetPriority() override;
    void    STDMETHODCALLTYPE PreLoad() override;
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override;

    HRESULT STDMETHODCALLTYPE Lock(UINT OffsetToLock, UINT SizeToLock, void** ppbData, DWORD Flags) override;
    HRESULT STDMETHODCALLTYPE Unlock() override;
    HRESULT STDMETHODCALLTYPE GetDesc(D3DVERTEXBUFFER_DESC* pDesc) override;

    BufferHandle GetHandle() const { return m_handle; }
    UINT GetLength() const { return m_length; }
    DWORD GetFVF() const { return m_fvf; }

private:
    std::atomic<ULONG> m_refCount{1};
    ProxyDevice9* m_device = nullptr;
    std::shared_ptr<std::atomic<bool>> m_deviceAlive;
    UINT m_length = 0;
    DWORD m_usage = 0;
    DWORD m_fvf = 0;
    D3DPOOL m_pool = D3DPOOL_DEFAULT;
    DWORD m_priority = 0;

    std::vector<uint8_t> m_shadow;
    BufferHandle m_handle = 0;
    UINT m_lockOffset = 0;
    UINT m_lockSize = 0;
    bool m_locked = false;
    bool m_readOnlyLock = false;
};

class ProxyIndexBuffer9 final : public IDirect3DIndexBuffer9 {
public:
    ProxyIndexBuffer9(ProxyDevice9* dev, UINT length, DWORD usage, D3DFORMAT format, D3DPOOL pool);
    ~ProxyIndexBuffer9();

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppvObj) override;
    ULONG   STDMETHODCALLTYPE AddRef() override;
    ULONG   STDMETHODCALLTYPE Release() override;

    HRESULT STDMETHODCALLTYPE GetDevice(IDirect3DDevice9** ppDevice) override;
    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID refguid, const void* pData, DWORD SizeOfData, DWORD Flags) override;
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID refguid, void* pData, DWORD* pSizeOfData) override;
    HRESULT STDMETHODCALLTYPE FreePrivateData(REFGUID refguid) override;
    DWORD   STDMETHODCALLTYPE SetPriority(DWORD PriorityNew) override;
    DWORD   STDMETHODCALLTYPE GetPriority() override;
    void    STDMETHODCALLTYPE PreLoad() override;
    D3DRESOURCETYPE STDMETHODCALLTYPE GetType() override;

    HRESULT STDMETHODCALLTYPE Lock(UINT OffsetToLock, UINT SizeToLock, void** ppbData, DWORD Flags) override;
    HRESULT STDMETHODCALLTYPE Unlock() override;
    HRESULT STDMETHODCALLTYPE GetDesc(D3DINDEXBUFFER_DESC* pDesc) override;

    BufferHandle GetHandle() const { return m_handle; }
    D3DFORMAT GetFormat() const { return m_format; }
    const std::vector<uint8_t>& GetShadow() const { return m_shadow; }

private:
    std::atomic<ULONG> m_refCount{1};
    ProxyDevice9* m_device = nullptr;
    std::shared_ptr<std::atomic<bool>> m_deviceAlive;
    UINT m_length = 0;
    DWORD m_usage = 0;
    D3DFORMAT m_format = D3DFMT_INDEX16;
    D3DPOOL m_pool = D3DPOOL_DEFAULT;
    DWORD m_priority = 0;

    std::vector<uint8_t> m_shadow;
    BufferHandle m_handle = 0;
    UINT m_lockOffset = 0;
    UINT m_lockSize = 0;
    bool m_locked = false;
    bool m_readOnlyLock = false;
};

} // namespace sw
