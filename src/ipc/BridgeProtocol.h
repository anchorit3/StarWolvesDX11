#pragma once

#include "../rhi/IRenderBackend.h"

#include <cstdint>
#include <cstring>

namespace sw::ipc {

constexpr uint32_t kBridgeMagic       = 0x53573634u; // 'SW64'
constexpr uint32_t kBridgeVersion     = 2u;
constexpr uint32_t kBridgeShmSize     = 64u * 1024u * 1024u;
constexpr uint32_t kBridgeHeaderSize  = 4096u;
constexpr uint32_t kBridgeCmdCapacity = kBridgeShmSize - kBridgeHeaderSize;

enum class BridgeCmdType : uint32_t {
    CreateBuffer        = 1,
    UpdateBuffer        = 2,
    DestroyBuffer       = 3,
    CreateTexture       = 4,
    UpdateTextureMip    = 5,
    SetTextureDebugName = 6,
    DestroyTexture      = 7,
    Clear               = 8,
    BeginFrame          = 9,
    Draw                = 10,
    DrawIndexed         = 11,
    DrawUser            = 12,
    Resize              = 13,
    EndFrame            = 14,
    Shutdown            = 15
};

#pragma pack(push, 4)

struct BridgeCmdHeader {
    BridgeCmdType type;
    uint32_t      payloadBytes;
};

struct BridgeCreateBufferCmd {
    uint32_t handle;
    uint32_t sizeBytes;
    uint8_t  isIndex;
    uint8_t  isDynamic;
    uint8_t  index32Bit;
    uint8_t  hasInitialData;
};

struct BridgeUpdateBufferCmd {
    uint32_t handle;
    uint32_t offset;
    uint32_t sizeBytes;
};

struct BridgeDestroyHandleCmd {
    uint32_t handle;
};

struct BridgeCreateTextureCmd {
    uint32_t handle;
    uint32_t width;
    uint32_t height;
    uint32_t mipLevels;
    uint32_t format;
    uint8_t  isRenderTarget;
    uint8_t  isDynamic;
    uint8_t  pad[2];
    char     debugName[256];
};

struct BridgeUpdateTextureMipCmd {
    uint32_t handle;
    uint32_t mip;
    uint32_t rowPitch;
    uint32_t dataBytes;
};

struct BridgeSetTexNameCmd {
    uint32_t handle;
    char     name[256];
};

struct BridgeClearCmd {
    uint8_t  color;
    uint8_t  depth;
    uint8_t  stencil;
    uint8_t  pad;
    uint32_t argb;
    float    z;
    uint32_t s;
};

struct BridgeDrawCmd {
    uint32_t prim;
    uint32_t vb;
    uint32_t startVertex;
    uint32_t primCount;
    FFPState state;
};

struct BridgeDrawIndexedCmd {
    uint32_t prim;
    uint32_t vb;
    uint32_t ib;
    int32_t  baseVertex;
    uint32_t startIndex;
    uint32_t primCount;
    FFPState state;
};

struct BridgeDrawUserCmd {
    uint32_t prim;
    uint32_t vcount;
    uint32_t stride;
    uint32_t icount;
    uint8_t  hasIndices;
    uint8_t  index32;
    uint8_t  pad[2];
    FFPState state;
};

struct BridgeResizeCmd {
    uint32_t width;
    uint32_t height;
    uint32_t virtualWidth;
    uint32_t virtualHeight;
};

struct BridgeOverrides {
    uint8_t  wireframe;
    uint8_t  show3D;
    uint8_t  showUI;
    uint8_t  vsync;
    uint32_t forceAnisotropy;
    uint32_t msaaSamples;
    uint8_t  disableLighting;
    uint8_t  disableFog;
    uint8_t  disableAlphaTest;
    uint8_t  hdrBloomEnabled;
    int32_t  toneMapMode;
    float    bloomIntensity;
    float    bloomThreshold;
    float    bloomKnee;
    float    additiveHdrBoost;
    float    exposure;
    uint8_t  perPixelLighting;
    uint8_t  pad[3];
    float    specularStrength;
    float    specularPower;
    float    rimStrength;
    float    rimPower;
    float    microBumpStrength;

    uint8_t  rtEnabled;
    uint8_t  rtShadows;
    uint8_t  rtAO;
    uint8_t  rtReflections;
    uint8_t  rtDynamicLights;
    uint8_t  padRt[3];
    int32_t  rtShadowSamples;
    int32_t  rtAOSamples;
    int32_t  rtDebugView;
    float    rtShadowStrength;
    float    rtShadowSoftness;
    float    rtAOStrength;
    float    rtAORadius;
    float    rtReflectionStrength;
    float    rtDynLightStrength;
};

struct BridgeStats {
    float    fps;
    float    frameMs;
    uint32_t width;
    uint32_t height;
    uint32_t virtualWidth;
    uint32_t virtualHeight;
    uint8_t  borderless;
    uint8_t  pad[3];
    uint32_t drawCalls3D;
    uint32_t drawCallsUI;
    uint32_t triangles3D;
    uint32_t trianglesUI;
    uint32_t activeTextureCount;
    uint32_t msaaSamples;
    uint32_t dxrTier;
    uint32_t rtBlasCount;
    uint32_t rtTlasInstances;
    uint32_t rtDynamicLights;
};

struct BridgeShmHeader {
    uint32_t magic;
    uint32_t version;
    uint32_t clientPid;
    uint32_t hostPid;

    uint32_t width;
    uint32_t height;
    uint32_t virtualWidth;
    uint32_t virtualHeight;
    uint32_t windowed;

    uint32_t dxrTier; // 0=None, 1=DXR 1.0, 2=DXR 1.1
    char     hostBackendName[64];

    uint64_t sharedTexHandleInClient;
    uint64_t sharedFenceHandleInClient;
    uint64_t sharedTargetGeneration;

    uint64_t hostSignalFenceValue;
    uint64_t clientDoneFenceValue;

    uint32_t hostReady;
    uint32_t hostError;
    uint32_t shutdownRequested;
    uint32_t cmdBytesUsed;
    uint32_t cmdIsFlushOnly;
    uint32_t reserved0;

    BridgeOverrides overrides;
    BridgeStats     stats;
    char            gameDir[260];
};

#pragma pack(pop)

static_assert(sizeof(BridgeShmHeader) <= kBridgeHeaderSize, "BridgeShmHeader exceeds 4096 bytes");

inline BridgeOverrides ToBridgeOverrides(const DebugOverrides& o) {
    BridgeOverrides b{};
    b.wireframe         = o.wireframe ? 1 : 0;
    b.show3D            = o.show3D ? 1 : 0;
    b.showUI            = o.showUI ? 1 : 0;
    b.vsync             = o.vsync ? 1 : 0;
    b.forceAnisotropy   = o.forceAnisotropy;
    b.msaaSamples       = o.msaaSamples;
    b.disableLighting   = o.disableLighting ? 1 : 0;
    b.disableFog        = o.disableFog ? 1 : 0;
    b.disableAlphaTest  = o.disableAlphaTest ? 1 : 0;
    b.hdrBloomEnabled   = o.hdrBloomEnabled ? 1 : 0;
    b.toneMapMode       = o.toneMapMode;
    b.bloomIntensity    = o.bloomIntensity;
    b.bloomThreshold    = o.bloomThreshold;
    b.bloomKnee         = o.bloomKnee;
    b.additiveHdrBoost  = o.additiveHdrBoost;
    b.exposure          = o.exposure;
    b.perPixelLighting  = o.perPixelLighting ? 1 : 0;
    b.specularStrength  = o.specularStrength;
    b.specularPower     = o.specularPower;
    b.rimStrength       = o.rimStrength;
    b.rimPower          = o.rimPower;
    b.microBumpStrength = o.microBumpStrength;
    b.rtEnabled            = o.rtEnabled ? 1 : 0;
    b.rtShadows            = o.rtShadows ? 1 : 0;
    b.rtAO                 = o.rtAO ? 1 : 0;
    b.rtReflections        = o.rtReflections ? 1 : 0;
    b.rtDynamicLights      = o.rtDynamicLights ? 1 : 0;
    b.rtShadowSamples      = o.rtShadowSamples;
    b.rtAOSamples          = o.rtAOSamples;
    b.rtDebugView          = o.rtDebugView;
    b.rtShadowStrength     = o.rtShadowStrength;
    b.rtShadowSoftness     = o.rtShadowSoftness;
    b.rtAOStrength         = o.rtAOStrength;
    b.rtAORadius           = o.rtAORadius;
    b.rtReflectionStrength = o.rtReflectionStrength;
    b.rtDynLightStrength   = o.rtDynLightStrength;
    return b;
}

inline DebugOverrides FromBridgeOverrides(const BridgeOverrides& b) {
    DebugOverrides o{};
    o.wireframe         = b.wireframe != 0;
    o.show3D            = b.show3D != 0;
    o.showUI            = b.showUI != 0;
    o.vsync             = b.vsync != 0;
    o.forceAnisotropy   = b.forceAnisotropy;
    o.msaaSamples       = b.msaaSamples;
    o.disableLighting   = b.disableLighting != 0;
    o.disableFog        = b.disableFog != 0;
    o.disableAlphaTest  = b.disableAlphaTest != 0;
    o.hdrBloomEnabled   = b.hdrBloomEnabled != 0;
    o.toneMapMode       = b.toneMapMode;
    o.bloomIntensity    = b.bloomIntensity;
    o.bloomThreshold    = b.bloomThreshold;
    o.bloomKnee         = b.bloomKnee;
    o.additiveHdrBoost  = b.additiveHdrBoost;
    o.exposure          = b.exposure;
    o.perPixelLighting  = b.perPixelLighting != 0;
    o.specularStrength  = b.specularStrength;
    o.specularPower     = b.specularPower;
    o.rimStrength       = b.rimStrength;
    o.rimPower          = b.rimPower;
    o.microBumpStrength = b.microBumpStrength;
    o.rtEnabled            = b.rtEnabled != 0;
    o.rtShadows            = b.rtShadows != 0;
    o.rtAO                 = b.rtAO != 0;
    o.rtReflections        = b.rtReflections != 0;
    o.rtDynamicLights      = b.rtDynamicLights != 0;
    o.rtShadowSamples      = b.rtShadowSamples;
    o.rtAOSamples          = b.rtAOSamples;
    o.rtDebugView          = b.rtDebugView;
    o.rtShadowStrength     = b.rtShadowStrength;
    o.rtShadowSoftness     = b.rtShadowSoftness;
    o.rtAOStrength         = b.rtAOStrength;
    o.rtAORadius           = b.rtAORadius;
    o.rtReflectionStrength = b.rtReflectionStrength;
    o.rtDynLightStrength   = b.rtDynLightStrength;
    return o;
}

inline BridgeStats ToBridgeStats(const FrameStats& s) {
    BridgeStats b{};
    b.fps                = s.fps;
    b.frameMs            = s.frameMs;
    b.width              = s.width;
    b.height             = s.height;
    b.virtualWidth       = s.virtualWidth;
    b.virtualHeight      = s.virtualHeight;
    b.borderless         = s.borderless ? 1 : 0;
    b.drawCalls3D        = s.drawCalls3D;
    b.drawCallsUI        = s.drawCallsUI;
    b.triangles3D        = s.triangles3D;
    b.trianglesUI        = s.trianglesUI;
    b.activeTextureCount = s.activeTextureCount;
    b.msaaSamples        = s.msaaSamples;
    b.dxrTier            = s.dxrTier;
    b.rtBlasCount        = s.rtBlasCount;
    b.rtTlasInstances    = s.rtTlasInstances;
    b.rtDynamicLights    = s.rtDynamicLights;
    return b;
}

inline FrameStats FromBridgeStats(const BridgeStats& b) {
    FrameStats s{};
    s.fps                = b.fps;
    s.frameMs            = b.frameMs;
    s.width              = b.width;
    s.height             = b.height;
    s.virtualWidth       = b.virtualWidth;
    s.virtualHeight      = b.virtualHeight;
    s.borderless         = b.borderless != 0;
    s.drawCalls3D        = b.drawCalls3D;
    s.drawCallsUI        = b.drawCallsUI;
    s.triangles3D        = b.triangles3D;
    s.trianglesUI        = b.trianglesUI;
    s.activeTextureCount = b.activeTextureCount;
    s.msaaSamples        = b.msaaSamples;
    s.dxrTier            = b.dxrTier;
    s.rtBlasCount        = b.rtBlasCount;
    s.rtTlasInstances    = b.rtTlasInstances;
    s.rtDynamicLights    = b.rtDynamicLights;
    return s;
}

inline uint32_t AlignBridgeUp(uint32_t v, uint32_t align = 8u) {
    return (v + align - 1u) & ~(align - 1u);
}

} // namespace sw::ipc
