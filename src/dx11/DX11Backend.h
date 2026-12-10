#pragma once

#include "../rhi/IRenderBackend.h"
#include "DX11Pipeline.h"
#include "DX11PostProcess.h"

#include <d3d11.h>
#include <dxgi1_5.h>
#include <wrl/client.h>
#include <chrono>
#include <mutex>
#include <unordered_map>

namespace sw {

class DX11Backend final : public IRenderBackend {
public:
    DX11Backend() = default;
    ~DX11Backend() override;

    const char* GetBackendName() const override { return "Direct3D 11 (RHI)"; }
    bool Init(HWND hwnd, uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight, bool windowed) override;
    bool Resize(uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight, bool windowed) override;
    void Shutdown() override;

    BufferHandle CreateBuffer(const BufferDesc& desc, const void* initialData) override;
    void UpdateBuffer(BufferHandle handle, uint32_t offset, uint32_t size, const void* data) override;
    void DestroyBuffer(BufferHandle handle) override;

    TextureHandle CreateTexture(const TextureDesc& desc) override;
    void UpdateTextureMip(TextureHandle handle, uint32_t mip, const void* data, uint32_t rowPitch) override;
    void SetTextureDebugName(TextureHandle handle, const char* name) override;
    void DestroyTexture(TextureHandle handle) override;

    void Clear(bool color, bool depth, bool stencil, uint32_t argb, float z, uint32_t s) override;
    void BeginFrame() override;

    void Draw(PrimitiveType prim, BufferHandle vb, uint32_t startVertex, uint32_t primCount, const FFPState& state) override;
    void DrawIndexed(PrimitiveType prim, BufferHandle vb, BufferHandle ib, int32_t baseVertex, uint32_t startIndex, uint32_t primCount, const FFPState& state) override;
    void DrawUser(PrimitiveType prim, const void* vdata, uint32_t vcount, uint32_t stride, const void* idata, uint32_t icount, bool index32, const FFPState& state) override;

    void EndFrameAndPresent(const std::function<void()>& overlayCallback) override;

    FrameStats GetStats() const override;
    DebugOverrides& GetOverrides() override { return m_overrides; }
    std::vector<TextureInfoEntry> GetTextureList() const override;

    void* GetNativeDevice() const override { return m_device.Get(); }
    void* GetNativeContext() const override { return m_context.Get(); }
    HWND  GetHWND() const override { return m_hwnd; }

    bool InitImGui() override;
    void ShutdownImGui() override;
    void BeginImGuiFrame() override;
    void RenderImGuiDrawData(void* drawData) override;

    static bool QueryAdapterModes(std::vector<std::pair<uint32_t, uint32_t>>& outModes, std::string& outAdapterDesc);

private:
    struct GPUBuffer {
        BufferDesc desc;
        Microsoft::WRL::ComPtr<ID3D11Buffer> buffer;
    };

    struct GPUTexture {
        TextureDesc desc;
        DXGI_FORMAT dxgiFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
        Microsoft::WRL::ComPtr<ID3D11Texture2D> texture;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    };

    bool CreateSwapChainResources(uint32_t width, uint32_t height);
    bool RecreateSceneTargets(uint32_t width, uint32_t height);
    uint32_t ResolveSupportedMSAA(uint32_t requested) const;
    void ApplyWindowMode(HWND hwnd, uint32_t width, uint32_t height, bool windowed, bool preservePos = false);
    void BindBoundTextures(const FFPState& state);
    void RecordDrawStats(PrimitiveType prim, uint32_t primCount, RenderPass pass);
    ID3D11RenderTargetView* GetSceneRTV() const;

    HWND m_hwnd = nullptr;
    uint32_t m_width = 1280;
    uint32_t m_height = 720;
    uint32_t m_virtualWidth = 1280;
    uint32_t m_virtualHeight = 720;
    bool m_windowed = true;
    bool m_allowTearing = false;
    uint32_t m_requestedMsaaSamples = 4;
    uint32_t m_msaaSamples = 1;

    HMODULE m_d3d11Mod = nullptr;
    HMODULE m_dxgiMod = nullptr;

    Microsoft::WRL::ComPtr<IDXGIFactory2>           m_factory;
    Microsoft::WRL::ComPtr<ID3D11Device>            m_device;
    Microsoft::WRL::ComPtr<ID3D11DeviceContext>     m_context;
    Microsoft::WRL::ComPtr<IDXGISwapChain1>         m_swapChain;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView>  m_rtv;
    Microsoft::WRL::ComPtr<ID3D11Texture2D>         m_hdrTex;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView>  m_hdrRtv;
    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> m_hdrSrv;
    Microsoft::WRL::ComPtr<ID3D11Texture2D>         m_hdrMsaaTex;
    Microsoft::WRL::ComPtr<ID3D11RenderTargetView>  m_hdrMsaaRtv;
    Microsoft::WRL::ComPtr<ID3D11Texture2D>         m_depthTex;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilView>  m_dsv;

    DX11Pipeline    m_pipeline;
    DX11PostProcess m_postProcess;

    uint32_t m_nextHandle = 1;
    std::unordered_map<BufferHandle, GPUBuffer> m_buffers;
    mutable std::mutex m_texMutex;
    std::unordered_map<TextureHandle, GPUTexture> m_textures;

    DebugOverrides m_overrides{};
    FrameStats m_stats{};
    std::chrono::steady_clock::time_point m_lastFrameTime{};
    float m_fpsAccum = 0.0f;
    uint32_t m_fpsFrames = 0;
};

} // namespace sw
