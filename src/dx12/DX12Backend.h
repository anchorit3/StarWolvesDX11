#pragma once

#include "../rhi/IRenderBackend.h"
#include "DX12Pipeline.h"
#include "DX12PostProcess.h"
#include "DX12RayTracing.h"
#include "DX12ShaderCompiler.h"

#include <d3d12.h>
#include <dxgi1_5.h>
#include <wrl/client.h>
#include <array>
#include <chrono>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace sw {

class DX12Backend final : public IRenderBackend {
public:
    static constexpr uint32_t kFrameCount       = 2;
    static constexpr uint32_t kUploadRingSize   = 64 * 1024 * 1024;
    static constexpr uint32_t kMaxRtvSlots      = 32;
    static constexpr uint32_t kMaxDsvSlots      = 4;
    static constexpr uint32_t kMaxSrvSlots      = 8192;
    static constexpr uint32_t kSlotImGuiFont    = 0;
    static constexpr uint32_t kSlotWhiteTex     = 1;
    static constexpr uint32_t kSlotHdrSrv       = 2;
    static constexpr uint32_t kSlotBloomBase    = 3;  // 3..7 (5 mips)
    static constexpr uint32_t kFirstTexSrvSlot  = 16; // 8..15 reserved for Phase 3B DXR

    DX12Backend() = default;
    ~DX12Backend() override;

    const char* GetBackendName() const override { return m_backendName.c_str(); }
    bool Init(HWND hwnd, uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight, bool windowed) override;
    bool Resize(uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight, bool windowed) override;
    void Shutdown() override;

    // Out-of-process 64-bit host mode (Milestone 3B-1)
    bool InitHeadless(uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight,
                      const std::string& compilerDir, HANDLE clientProcessHandle);
    bool ResizeHeadless(uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight);
    void EndFrameHeadless(uint64_t waitClientFenceVal, uint64_t& outHostSignalFenceVal);

    void CreateBufferWithHandle(BufferHandle handle, const BufferDesc& desc, const void* initialData);
    void CreateTextureWithHandle(TextureHandle handle, const TextureDesc& desc);

    uint32_t GetDxrTier() const { return m_dxrTier; }
    uint64_t GetClientSharedTexHandle() const { return m_clientSharedTexHandle; }
    uint64_t GetClientSharedFenceHandle() const { return m_clientSharedFenceHandle; }
    uint64_t GetSharedTargetGeneration() const { return m_sharedTargetGeneration; }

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
        Microsoft::WRL::ComPtr<ID3D12Resource>         uploadRing;
        uint8_t* uploadCpu = nullptr;
        uint32_t uploadOffset = 0;
        uint64_t fenceValue = 0;
    };

    struct UploadAllocation {
        uint8_t*                  cpu = nullptr;
        D3D12_GPU_VIRTUAL_ADDRESS gpuVA = 0;
        ID3D12Resource*           resource = nullptr;
        uint32_t                  offset = 0;
    };

    struct DeferredRelease {
        uint64_t fenceValue = 0;
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
        int32_t freeSrvSlot = -1;
    };

    struct GPUBuffer {
        BufferDesc desc;
        Microsoft::WRL::ComPtr<ID3D12Resource> gpuRes;
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
        std::vector<uint8_t>  cpuData;
        bool                  dirty = true;
        uint64_t              uploadedEpoch = UINT64_MAX;
        D3D12_GPU_VIRTUAL_ADDRESS frameGpuVA = 0;
    };

    struct GPUTexture {
        TextureDesc desc;
        DXGI_FORMAT dxgiFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
        Microsoft::WRL::ComPtr<ID3D12Resource> texture;
        D3D12_RESOURCE_STATES state = D3D12_RESOURCE_STATE_COMMON;
        uint32_t srvSlot = 0;
        Float4 avgColor{0.65f, 0.65f, 0.70f, 1.0f};
        bool isTacticalUI = false;
        bool isLightEmitter = false;
    };

    struct QueuedCmd {
        enum class Type : uint8_t { Clear = 0, Draw = 1 };
        Type type = Type::Draw;

        bool     clearColor = false;
        bool     clearDepth = false;
        bool     clearStencil = false;
        uint32_t clearArgb = 0;
        float    clearZ = 1.0f;
        uint32_t clearS = 0;

        ID3D12PipelineState* pso = nullptr;
        D3D12_VIEWPORT viewport{};
        D3D12_RECT     scissorRect{};
        D3D12_GPU_VIRTUAL_ADDRESS cbTransformVA = 0;
        D3D12_GPU_VIRTUAL_ADDRESS cbLightingVA  = 0;
        D3D12_GPU_VIRTUAL_ADDRESS cbPixelVA     = 0;
        D3D12_GPU_DESCRIPTOR_HANDLE srv0{};
        D3D12_GPU_DESCRIPTOR_HANDLE srv1{};
        D3D12_GPU_DESCRIPTOR_HANDLE samp0{};
        D3D12_GPU_DESCRIPTOR_HANDLE samp1{};
        D3D12_VERTEX_BUFFER_VIEW vbv{};
        D3D12_INDEX_BUFFER_VIEW  ibv{};
        bool     hasIB = false;
        D3D_PRIMITIVE_TOPOLOGY topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        uint32_t vertexOrIndexCount = 0;
        uint32_t startVertexOrIndex = 0;
        int32_t  baseVertex = 0;
    };

    D3D12_CPU_DESCRIPTOR_HANDLE GetRtvCpu(uint32_t slot) const;
    D3D12_CPU_DESCRIPTOR_HANDLE GetDsvCpu(uint32_t slot) const;
    D3D12_CPU_DESCRIPTOR_HANDLE GetSrvCpu(uint32_t slot) const;
    D3D12_GPU_DESCRIPTOR_HANDLE GetSrvGpu(uint32_t slot) const;

    void WaitForFenceValue(uint64_t value);
    void WaitForGpu();
    void RetireDeferredResources();
    void EnsureCommandListOpen();
    void FlushUploadCommands();
    bool EnsureUploadSpace(uint32_t neededBytes);
    UploadAllocation AllocateUpload(uint32_t sizeBytes, uint32_t alignment);

    void TransitionResource(ID3D12Resource* res, D3D12_RESOURCE_STATES& curState, D3D12_RESOURCE_STATES newState);
    bool InitCommon(HWND hwnd, uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight,
                    bool windowed, bool headless, const std::string& compilerDir, HANDLE clientProcessHandle);
    BufferHandle CreateBufferInternal(BufferHandle handle, const BufferDesc& desc, const void* initialData);
    TextureHandle CreateTextureInternal(TextureHandle handle, const TextureDesc& desc);
    bool CreateSharedFence();
    bool CreateSharedOutputTarget(uint32_t width, uint32_t height);
    void CreateBackBufferRTVs();
    bool CreateDefaultWhiteTexture();
    bool CreateSwapChainResources(uint32_t width, uint32_t height);
    bool RecreateSceneTargets(uint32_t width, uint32_t height);
    uint32_t ResolveSupportedMSAA(uint32_t requested) const;
    void ApplyWindowMode(HWND hwnd, uint32_t width, uint32_t height, bool windowed, bool preservePos = false);

    DXGI_FORMAT GetSceneRTVFormat() const;
    uint32_t GetSceneSampleCount() const;
    D3D12_CPU_DESCRIPTOR_HANDLE GetSceneRTV() const;
    void EnsureSceneTargetRenderable();

    bool BindDrawState(const FFPState& state, PrimitiveType prim);
    bool PrepareDrawState(const FFPState& state, PrimitiveType prim, QueuedCmd& outCmd);
    void ExecuteClearImmediate(bool color, bool depth, bool stencil, uint32_t argb, float z, uint32_t s);
    void FlushQueuedDraws(bool buildRT);
    Float4 GetTextureAvgColor(TextureHandle handle) const;
    void GetTextureFlags(TextureHandle handle, bool& outIsTacticalUI, bool& outIsLightEmitter) const;
    void TryRecordRTLightCandidate(PrimitiveType prim, const FFPState& state, const void* cpuVerts, uint32_t vcount, uint32_t stride, uint32_t startVert);
    bool IsRTCasterDraw(const FFPState& state, PrimitiveType prim);
    void RecordDrawStats(PrimitiveType prim, uint32_t primCount, RenderPass pass);

    HWND m_hwnd = nullptr;
    uint32_t m_width = 1280;
    uint32_t m_height = 720;
    uint32_t m_virtualWidth = 1280;
    uint32_t m_virtualHeight = 720;
    bool m_windowed = true;
    bool m_headless = false;
    bool m_allowTearing = false;
    uint32_t m_requestedMsaaSamples = 4;
    uint32_t m_msaaSamples = 1;
    uint32_t m_dxrTier = 0; // 0=none, 1=DXR 1.0, 2=DXR 1.1
    std::string m_backendName = "Direct3D 12 (RHI)";

    HANDLE   m_clientProcess = nullptr;
    uint64_t m_clientSharedTexHandle = 0;
    uint64_t m_clientSharedFenceHandle = 0;
    uint64_t m_sharedTargetGeneration = 0;
    uint64_t m_sharedFenceValue = 0;
    Microsoft::WRL::ComPtr<ID3D12Fence>    m_sharedFence;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_sharedOutputTex;
    D3D12_RESOURCE_STATES                  m_sharedOutputState = D3D12_RESOURCE_STATE_COMMON;

    HMODULE m_dxgiMod = nullptr;
    HMODULE m_d3d12Mod = nullptr;

    Microsoft::WRL::ComPtr<IDXGIFactory4>              m_factory;
    Microsoft::WRL::ComPtr<ID3D12Device>               m_device;
    Microsoft::WRL::ComPtr<ID3D12CommandQueue>         m_cmdQueue;
    Microsoft::WRL::ComPtr<IDXGISwapChain3>            m_swapChain;
    Microsoft::WRL::ComPtr<ID3D12GraphicsCommandList>  m_cmdList;
    bool m_cmdListOpen = false;

    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_rtvHeap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_dsvHeap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_srvHeap;
    Microsoft::WRL::ComPtr<ID3D12DescriptorHeap> m_samplerHeap;
    uint32_t m_rtvDescInc = 0;
    uint32_t m_dsvDescInc = 0;
    uint32_t m_srvDescInc = 0;
    uint32_t m_samplerDescInc = 0;

    std::array<FrameContext, kFrameCount>                m_frames{};
    std::array<Microsoft::WRL::ComPtr<ID3D12Resource>, kFrameCount> m_backBuffers{};
    std::array<D3D12_RESOURCE_STATES, kFrameCount>       m_backBufferStates{};
    uint32_t m_frameIdx = 0;
    uint64_t m_totalFrames = 0;
    uint64_t m_uploadEpoch = 0;

    Microsoft::WRL::ComPtr<ID3D12Fence> m_fence;
    HANDLE   m_fenceEvent = nullptr;
    uint64_t m_fenceValue = 0;

    Microsoft::WRL::ComPtr<ID3D12Resource> m_whiteTex;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_hdrTex;
    D3D12_RESOURCE_STATES                  m_hdrState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_hdrMsaaTex;
    D3D12_RESOURCE_STATES                  m_hdrMsaaState = D3D12_RESOURCE_STATE_RENDER_TARGET;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_depthTex;

    DX12ShaderCompiler m_compiler;
    DX12Pipeline       m_pipeline;
    DX12PostProcess    m_postProcess;
    DX12RayTracing     m_rt;

    std::vector<QueuedCmd>   m_queuedCmds;
    std::vector<RTBuildItem> m_rtBuildItems;
    Float4                   m_frameCameraPosWorld{0.0f, 0.0f, 0.0f, 1.0f};
    bool                     m_flushingUpload = false;
    uint32_t                 m_frameTlasInstances = 0;
    uint32_t                 m_frameDynLights = 0;
    uint32_t                 m_midFrameFlushCount = 0;
    bool                     m_hasSample3DState = false;
    FFPState                 m_sample3DState{};
    PrimitiveType            m_sample3DPrim = PrimitiveType::TriangleList;

    uint32_t m_nextHandle = 1;
    std::unordered_map<BufferHandle, GPUBuffer> m_buffers;
    mutable std::mutex m_texMutex;
    std::unordered_map<TextureHandle, GPUTexture> m_textures;
    std::vector<uint32_t> m_freeSrvSlots;
    std::deque<DeferredRelease> m_deferredReleases;

    bool m_imguiInitialized = false;
    DebugOverrides m_overrides{};
    FrameStats     m_stats{};
    std::chrono::steady_clock::time_point m_lastFrameTime{};
    float    m_fpsAccum = 0.0f;
    uint32_t m_fpsFrames = 0;
};

} // namespace sw
