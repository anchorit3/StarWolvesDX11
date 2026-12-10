#pragma once

#include "../rhi/IRenderBackend.h"
#include "../ipc/BridgeProtocol.h"

#include <d3d12.h>
#include <dxgi1_4.h>
#include <dxgi1_5.h>
#include <wrl/client.h>
#include <array>
#include <chrono>
#include <mutex>
#include <string>
#include <unordered_map>

namespace sw {

// 32-bit client proxy implementing IRenderBackend inside StarWolves.exe.
// Forwards all rendering commands over 64 MB Shared Memory IPC to sw_dx12_host64.exe,
// receives a GPU Shared NT Handle texture rendered with full 64-bit DX12+DXR,
// presents it onto the game HWND, and renders the F11 Dear ImGui overlay natively.
class DX12BridgeBackend final : public IRenderBackend {
public:
    static constexpr uint32_t kFrameCount = 2;

    DX12BridgeBackend() = default;
    ~DX12BridgeBackend() override;

    const char* GetBackendName() const override { return m_backendName.c_str(); }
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
    void* GetNativeContext() const override { return m_cmdList.Get(); }
    HWND  GetHWND() const override { return m_hwnd; }

    bool InitImGui() override;
    void ShutdownImGui() override;
    void BeginImGuiFrame() override;
    void RenderImGuiDrawData(void* drawData) override;

private:
    struct FrameContext {
        Microsoft::WRL::ComPtr<ID3D12CommandAllocator> cmdAlloc;
        uint64_t fenceValue = 0;
    };

    struct LocalTexMeta {
        TextureDesc desc;
    };

    bool InitPresenterDX12();
    void ApplyWindowMode(HWND hwnd, uint32_t width, uint32_t height, bool windowed, bool preservePos = false);
    void CreateBackBufferRTVs();
    D3D12_CPU_DESCRIPTOR_HANDLE GetRtvCpu(uint32_t slot) const;
    bool OpenSharedHostObjects();
    bool ReopenSharedTextureFromHeader();
    void WaitForFenceValue(uint64_t val);
    void WaitForGpu();

    uint8_t* BeginAppendCommand(ipc::BridgeCmdType type, uint32_t payloadBytes);
    bool     FlushToHost(bool isFlushOnly);

    HWND m_hwnd = nullptr;
    uint32_t m_width = 1280;
    uint32_t m_height = 720;
    uint32_t m_virtualWidth = 1280;
    uint32_t m_virtualHeight = 720;
    bool m_windowed = true;
    bool m_allowTearing = false;
    bool m_hostBroken = false;
    std::string m_backendName = "Direct3D 12 x64 Bridge";

    // IPC + child host process
    HANDLE   m_shmMap = nullptr;
    uint8_t* m_shmBase = nullptr;
    ipc::BridgeShmHeader* m_hdr = nullptr;
    HANDLE   m_evC2H = nullptr;
    HANDLE   m_evH2C = nullptr;
    HANDLE   m_hostProc = nullptr;

    // Lightweight 32-bit DX12 presenter
    HMODULE m_dxgiMod = nullptr;
    HMODULE m_d3d12Mod = nullptr;
    Microsoft::WRL::ComPtr<IDXGIFactory4>             m_factory;
    Microsoft::WRL::ComPtr<ID3D12Device>              m_device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue>        m_cmdQueue;
    Microsoft::WRL::ComPtr<IDXGISwapChain3>           m_swapChain;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>      m_rtvHeap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>      m_imguiSrvHeap;
    uint32_t m_rtvDescInc = 0;

    std::array<FrameContext, kFrameCount>                           m_frames{};
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kFrameCount> m_backBuffers{};
    std::array<D3D12_RESOURCE_STATES, kFrameCount>                  m_backBufferStates{};
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList>               m_cmdList;
    uint32_t m_frameIdx = 0;

    Microsoft::WRL::ComPtr<ID3D12Fence> m_fence;
    HANDLE   m_fenceEvent = nullptr;
    uint64_t m_fenceValue = 0;

    Microsoft::WRL::ComPtr<ID3D12Fence>    m_sharedFence;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_sharedTex;
    uint64_t m_openSharedGen = 0;

    uint32_t m_nextHandle = 1;
    mutable std::mutex m_texMutex;
    std::unordered_map<TextureHandle, LocalTexMeta> m_texMeta;

    bool m_imguiInitialized = false;
    DebugOverrides m_overrides{};
    FrameStats     m_stats{};
    std::chrono::steady_clock::time_point m_lastFrameTime{};
    float    m_fpsAccum = 0.0f;
    uint32_t m_fpsFrames = 0;
};

} // namespace sw
