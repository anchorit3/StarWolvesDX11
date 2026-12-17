#pragma once

#include "../rhi/IRenderBackend.h"
#include <d3d9.h>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

namespace sw {

class ProxyDevice9;
class ProxyTexture9;

class ProxySurface9 final : public IDirect3DSurface9 {
public:
    ProxySurface9(ProxyDevice9* dev, ProxyTexture9* parentTex, UINT level,
                  UINT width, UINT height, D3DFORMAT format, D3DPOOL pool, DWORD usage);
    ~ProxySurface9() = default;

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

    HRESULT STDMETHODCALLTYPE GetContainer(REFIID riid, void** ppContainer) override;
    HRESULT STDMETHODCALLTYPE GetDesc(D3DSURFACE_DESC* pDesc) override;
    HRESULT STDMETHODCALLTYPE LockRect(D3DLOCKED_RECT* pLockedRect, const RECT* pRect, DWORD Flags) override;
    HRESULT STDMETHODCALLTYPE UnlockRect() override;
    HRESULT STDMETHODCALLTYPE GetDC(HDC* phdc) override;
    HRESULT STDMETHODCALLTYPE ReleaseDC(HDC hdc) override;

    const std::vector<uint8_t>& GetStagingData() const { return m_data; }
    UINT GetRowPitch() const { return m_pitch; }
    UINT GetWidth() const { return m_width; }
    UINT GetHeight() const { return m_height; }
    D3DFORMAT GetFormat() const { return m_format; }
    void SetSize(UINT w, UINT h) { m_width = w; m_height = h; }
    void CopyFromSurface(const ProxySurface9* src);

private:
    std::atomic<ULONG> m_refCount{1};
    ProxyDevice9* m_device = nullptr;
    std::shared_ptr<std::atomic<bool>> m_deviceAlive;
    ProxyTexture9* m_parentTex = nullptr;
    UINT m_level = 0;
    UINT m_width = 1;
    UINT m_height = 1;
    D3DFORMAT m_format = D3DFMT_A8R8G8B8;
    D3DPOOL m_pool = D3DPOOL_DEFAULT;
    DWORD m_usage = 0;
    DWORD m_priority = 0;

    UINT m_pitch = 0;
    std::vector<uint8_t> m_data;
    bool m_locked = false;
    bool m_readOnly = false;
};

class ProxyTexture9 final : public IDirect3DTexture9 {
public:
    ProxyTexture9(ProxyDevice9* dev, UINT width, UINT height, UINT levels,
                  DWORD usage, D3DFORMAT format, D3DPOOL pool, const std::string& debugName);
    ~ProxyTexture9();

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

    DWORD   STDMETHODCALLTYPE SetLOD(DWORD LODNew) override;
    DWORD   STDMETHODCALLTYPE GetLOD() override;
    DWORD   STDMETHODCALLTYPE GetLevelCount() override;
    HRESULT STDMETHODCALLTYPE SetAutoGenFilterType(D3DTEXTUREFILTERTYPE FilterType) override;
    D3DTEXTUREFILTERTYPE STDMETHODCALLTYPE GetAutoGenFilterType() override;
    void    STDMETHODCALLTYPE GenerateMipSubLevels() override;

    HRESULT STDMETHODCALLTYPE GetLevelDesc(UINT Level, D3DSURFACE_DESC* pDesc) override;
    HRESULT STDMETHODCALLTYPE GetSurfaceLevel(UINT Level, IDirect3DSurface9** ppSurfaceLevel) override;
    HRESULT STDMETHODCALLTYPE LockRect(UINT Level, D3DLOCKED_RECT* pLockedRect, const RECT* pRect, DWORD Flags) override;
    HRESULT STDMETHODCALLTYPE UnlockRect(UINT Level) override;
    HRESULT STDMETHODCALLTYPE AddDirtyRect(const RECT* pDirtyRect) override;

    TextureHandle GetHandle() const { return m_handle; }
    D3DPOOL GetPool() const { return m_pool; }
    const std::string& GetDebugName() const { return m_debugName; }
    bool IsUIName() const { return m_isUI; }
    bool IsOverridden() const { return m_isOverridden; }
    void UploadMip(UINT level);
    void CopyAllMipsFrom(const ProxyTexture9* src);

    static void RequestRefreshAllOverrides();
    static void ProcessPendingRefresh();

private:
    bool TryApplyOverride(bool forceReload = false);
    bool RestoreOriginalTexture();
    void RefreshOverrideState();

    std::atomic<ULONG> m_refCount{1};
    ProxyDevice9* m_device = nullptr;
    std::shared_ptr<std::atomic<bool>> m_deviceAlive;
    UINT m_width = 1;
    UINT m_height = 1;
    UINT m_levels = 1;
    DWORD m_usage = 0;
    D3DFORMAT m_format = D3DFMT_A8R8G8B8;
    D3DPOOL m_pool = D3DPOOL_DEFAULT;
    DWORD m_priority = 0;
    DWORD m_lod = 0;
    D3DTEXTUREFILTERTYPE m_autoGenFilter = D3DTEXF_LINEAR;

    TextureHandle m_handle = 0;
    std::string m_debugName;
    bool m_isUI = false;
    bool m_isOverridden = false;
    bool m_hasOriginalData = false;
    std::string m_overrideFilePath;
    std::vector<std::unique_ptr<ProxySurface9>> m_surfaces;
};

RHIFormat D3DFormatToRHI(D3DFORMAT fmt);

} // namespace sw
