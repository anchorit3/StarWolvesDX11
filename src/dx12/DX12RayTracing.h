#pragma once

#include "../rhi/IRenderBackend.h"

#include <d3d12.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <deque>
#include <unordered_map>
#include <vector>

namespace sw {

struct RTInstanceMeta {
    Float4 albedoAndMetal;   // .rgb = avg albedo, .a = metallic factor
    Float4 emissiveAndPad;   // .rgb = emissive
    Float4 centerAndRadius;  // .xyz = approx world center, .w = approx radius
};
static_assert(sizeof(RTInstanceMeta) == 48, "RTInstanceMeta size mismatch");

struct RTDynLight {
    Float4 posAndRange;      // .xyz = world pos, .w = effective range
    Float4 colorAndPower;    // .rgb = light color, .a = intensity
};
static_assert(sizeof(RTDynLight) == 32, "RTDynLight size mismatch");

struct alignas(16) HLSLRayTracingCB {
    uint32_t RTFlags;            // bit0=master active, bit1=shadows, bit2=AO, bit3=refl, bit4=dynLights
    uint32_t RTShadowSamples;
    uint32_t RTAOSamples;
    uint32_t RTDebugView;

    float    RTShadowStrength;
    float    RTShadowSoftness;
    float    RTAOStrength;
    float    RTAORadius;

    float    RTReflStrength;
    float    RTDynLightStrength;
    uint32_t NumRTInstances;
    uint32_t NumRTDynLights;

    uint32_t FrameIndex;
    float    Pad[3];

    RTDynLight DynLights[16];
};
static_assert(sizeof(HLSLRayTracingCB) % 16 == 0, "HLSLRayTracingCB alignment mismatch");

struct RTBuildItem {
    BufferHandle vbHandle = 0;
    BufferHandle ibHandle = 0;
    bool         vbIsDynamic = false;
    bool         ibIsDynamic = false;
    D3D12_GPU_VIRTUAL_ADDRESS vbGpuVA = 0;
    D3D12_GPU_VIRTUAL_ADDRESS ibGpuVA = 0;
    uint32_t     vbSizeBytes = 0;
    uint32_t     ibSizeBytes = 0;
    uint32_t     vertexStride = 0;
    uint32_t     startIndexOrVertex = 0;
    uint32_t     primCount = 0;
    int32_t      baseVertex = 0;
    bool         index32 = false;
    bool         hasIB = false;
    Matrix4x4    world{};
    Float4       albedoAndMetal{0.65f, 0.65f, 0.70f, 0.5f};
    Float4       emissiveAndPad{0.0f, 0.0f, 0.0f, 0.0f};
    Float4       centerAndRadius{0.0f, 0.0f, 0.0f, 10.0f};
};

class DX12RayTracing {
public:
    static constexpr uint32_t kFrameCount              = 2;
    static constexpr uint32_t kMaxRTInstances          = 2048;
    static constexpr uint32_t kMaxRTDynLights          = 16;
    static constexpr uint64_t kInitialScratchBytes     = 16ull * 1024ull * 1024ull;
    static constexpr uint64_t kInitialTlasBytes        = 4ull * 1024ull * 1024ull;
    static constexpr uint64_t kTransientBlasArenaBytes = 16ull * 1024ull * 1024ull;

    bool Init(ID3D12Device* device, ID3D12GraphicsCommandList* initCmdList);
    void Shutdown();

    bool IsReady() const { return m_ready; }

    void OnBufferModifiedOrDestroyed(BufferHandle handle, uint64_t retireFenceValue);
    void RetireDeferred(uint64_t completedFenceValue);

    void AddDynamicLightCandidate(const Float4& posWorld, const Float4& colorRGB, float approxRadius);

    void BuildScene(ID3D12GraphicsCommandList* cmd,
                    uint32_t frameIdx,
                    uint64_t frameNumber,
                    const std::vector<RTBuildItem>& items,
                    const Float4& cameraPosWorld,
                    const DebugOverrides& overrides,
                    uint64_t nextFenceValue);

    D3D12_GPU_VIRTUAL_ADDRESS GetActiveTlasVA() const { return m_activeTlasVA; }
    D3D12_GPU_VIRTUAL_ADDRESS GetActiveMetaVA() const { return m_activeMetaVA; }
    D3D12_GPU_VIRTUAL_ADDRESS GetActiveCbVA() const   { return m_activeCbVA; }

    uint32_t GetCachedBlasCount() const  { return static_cast<uint32_t>(m_blasCache.size()); }
    uint32_t GetLastTlasInstances() const { return m_lastTlasInstances; }
    uint32_t GetLastDynLightCount() const { return m_lastDynLights; }

private:
    struct BLASKey {
        BufferHandle vb = 0;
        BufferHandle ib = 0;
        int32_t      baseVertex = 0;
        uint32_t     startIndexOrVertex = 0;
        uint32_t     primCount = 0;
        uint32_t     vertexStride = 0;
        uint8_t      hasIB = 0;
        uint8_t      index32 = 0;
        uint8_t      pad[2] = {};

        bool operator==(const BLASKey& o) const;
    };

    struct BLASKeyHash {
        size_t operator()(const BLASKey& k) const;
    };

    struct CachedBLAS {
        Microsoft::WRL::ComPtr<ID3D12Resource> buffer;
        uint64_t sizeBytes = 0;
    };

    struct FrameRTResources {
        Microsoft::WRL::ComPtr<ID3D12Resource> tlasBuffer;
        uint64_t                               tlasSize = 0;

        Microsoft::WRL::ComPtr<ID3D12Resource> transientBlasArena;
        uint64_t                               transientBlasOffset = 0;

        Microsoft::WRL::ComPtr<ID3D12Resource> instanceDescUpload;
        D3D12_RAYTRACING_INSTANCE_DESC*        instanceDescCpu = nullptr;

        Microsoft::WRL::ComPtr<ID3D12Resource> instanceMetaUpload;
        RTInstanceMeta*                        instanceMetaCpu = nullptr;

        Microsoft::WRL::ComPtr<ID3D12Resource> rtCbUpload;
        HLSLRayTracingCB*                      rtCbCpu = nullptr;
    };

    struct DynLightCandidate {
        Float4 posWorld;
        Float4 colorRGB;
        float  radius = 30.0f;
    };

    struct DeferredRTRelease {
        uint64_t fenceValue = 0;
        Microsoft::WRL::ComPtr<ID3D12Resource> resource;
    };

    bool CreateBufferResource(uint64_t sizeBytes,
                              D3D12_HEAP_TYPE heapType,
                              D3D12_RESOURCE_FLAGS flags,
                              D3D12_RESOURCE_STATES initState,
                              Microsoft::WRL::ComPtr<ID3D12Resource>& outRes);
    bool EnsureScratch(ID3D12GraphicsCommandList4* cmd4,
                       uint64_t neededBytes,
                       uint64_t& curOffset,
                       uint64_t nextFenceValue);
    bool EnsureTlasSize(FrameRTResources& fc, uint64_t neededBytes, uint64_t nextFenceValue);
    void EmitUavBarrier(ID3D12GraphicsCommandList* cmd, ID3D12Resource* res);

    bool m_ready = false;
    ID3D12Device* m_device = nullptr;
    Microsoft::WRL::ComPtr<ID3D12Device5> m_device5;

    Microsoft::WRL::ComPtr<ID3D12Resource> m_scratchBuffer;
    uint64_t m_scratchSize = 0;

    std::array<FrameRTResources, kFrameCount> m_frames{};

    // Dummy 1-triangle BLAS/TLAS + 1-element Meta so t2/t3 never bind GPU VA 0
    Microsoft::WRL::ComPtr<ID3D12Resource> m_dummyVertsBuf;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_dummyBlasBuf;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_dummyTlasBuf;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_dummyInstDescBuf;
    Microsoft::WRL::ComPtr<ID3D12Resource> m_dummyMetaBuf;
    D3D12_GPU_VIRTUAL_ADDRESS m_dummyTlasVA = 0;
    D3D12_GPU_VIRTUAL_ADDRESS m_dummyMetaVA = 0;

    D3D12_GPU_VIRTUAL_ADDRESS m_activeTlasVA = 0;
    D3D12_GPU_VIRTUAL_ADDRESS m_activeMetaVA = 0;
    D3D12_GPU_VIRTUAL_ADDRESS m_activeCbVA   = 0;

    uint32_t m_lastTlasInstances = 0;
    uint32_t m_lastDynLights = 0;

    std::unordered_map<BLASKey, CachedBLAS, BLASKeyHash> m_blasCache;
    std::vector<DynLightCandidate> m_dynLightCandidates;
    std::deque<DeferredRTRelease> m_deferredReleases;
};

} // namespace sw
