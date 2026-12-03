#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct HWND__;
using HWND = HWND__*;

namespace sw {

enum class RenderPass : uint8_t {
    Scene3D = 0,
    UI      = 1,
    Unknown = 2
};

using BufferHandle  = uint32_t;
using TextureHandle = uint32_t;

enum class RHIFormat : uint32_t {
    Unknown = 0,
    B8G8R8A8_UNorm,
    B8G8R8X8_UNorm,
    R8G8B8_Expand,
    R5G6B5_Expand,
    A1R5G5B5_Expand,
    A4R4G4B4_Expand,
    L8_Expand,
    A8L8_Expand,
    A8_Expand,
    BC1_UNorm, // DXT1
    BC2_UNorm, // DXT2/3
    BC3_UNorm, // DXT4/5
    BC7_UNorm  // BC7 (BPTC)
};

enum class PrimitiveType : uint32_t {
    PointList = 1,
    LineList = 2,
    LineStrip = 3,
    TriangleList = 4,
    TriangleStrip = 5,
    TriangleFan = 6
};

struct TextureDesc {
    uint32_t width = 1;
    uint32_t height = 1;
    uint32_t mipLevels = 1;
    RHIFormat format = RHIFormat::B8G8R8A8_UNorm;
    bool isRenderTarget = false;
    bool isDynamic = false;
    std::string debugName;
};

struct BufferDesc {
    uint32_t sizeBytes = 0;
    bool isIndex = false;
    bool isDynamic = false;
    bool index32Bit = false;
};

struct Matrix4x4 {
    float m[4][4] = {
        {1.f, 0.f, 0.f, 0.f},
        {0.f, 1.f, 0.f, 0.f},
        {0.f, 0.f, 1.f, 0.f},
        {0.f, 0.f, 0.f, 1.f}
    };
};

struct Float4 {
    float x = 0.f, y = 0.f, z = 0.f, w = 0.f;
};

struct ViewportDesc {
    float x = 0.f;
    float y = 0.f;
    float width = 1280.f;
    float height = 720.f;
    float minZ = 0.f;
    float maxZ = 1.f;
};

struct ScissorRectDesc {
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;
};

struct MaterialState {
    Float4 diffuse  = {1.f, 1.f, 1.f, 1.f};
    Float4 ambient  = {1.f, 1.f, 1.f, 1.f};
    Float4 specular = {0.f, 0.f, 0.f, 0.f};
    Float4 emissive = {0.f, 0.f, 0.f, 0.f};
    float  power    = 0.f;
};

struct LightState {
    uint32_t type = 3; // 1=point, 2=spot, 3=directional
    Float4 diffuse  = {1.f, 1.f, 1.f, 1.f};
    Float4 specular = {0.f, 0.f, 0.f, 0.f};
    Float4 ambient  = {0.f, 0.f, 0.f, 0.f};
    Float4 position = {0.f, 0.f, 0.f, 1.f};
    Float4 direction = {0.f, 0.f, 1.f, 0.f};
    float range = 1000.f;
    float falloff = 1.f;
    float atten0 = 1.f;
    float atten1 = 0.f;
    float atten2 = 0.f;
    float theta = 0.f;
    float phi = 0.f;
    bool enabled = false;
};

struct TextureStageState {
    uint32_t colorOp   = 4; // D3DTOP_MODULATE for stage 0, DISABLE for stage 1
    uint32_t colorArg1 = 2; // D3DTA_TEXTURE
    uint32_t colorArg2 = 1; // D3DTA_CURRENT
    uint32_t alphaOp   = 2; // D3DTOP_SELECTARG1
    uint32_t alphaArg1 = 2; // D3DTA_TEXTURE
    uint32_t alphaArg2 = 1; // D3DTA_CURRENT
    uint32_t texCoordIndex = 0;
    uint32_t texTransformFlags = 0;
};

struct SamplerStateDesc {
    uint32_t addressU = 1; // D3DTADDRESS_WRAP
    uint32_t addressV = 1;
    uint32_t minFilter = 2; // D3DTEXF_LINEAR
    uint32_t magFilter = 2;
    uint32_t mipFilter = 2;
    uint32_t maxAnisotropy = 1;
};

struct FFPState {
    Matrix4x4 world;
    Matrix4x4 view;
    Matrix4x4 proj;
    std::array<Matrix4x4, 2> texTransform{};

    ViewportDesc viewport{};
    uint32_t fvf = 0;
    uint32_t vertexStride = 0;
    RenderPass renderPass = RenderPass::Scene3D;

    // Raster / Depth / Blend
    uint32_t cullMode = 3; // D3DCULL_CCW (D3D9 default)
    uint32_t fillMode = 3; // D3DFILL_SOLID
    bool zEnable = true;
    bool zWriteEnable = true;
    uint32_t zFunc = 4; // D3DCMP_LESSEQUAL
    bool alphaBlendEnable = false;
    uint32_t srcBlend = 2; // D3DBLEND_ONE
    uint32_t destBlend = 1; // D3DBLEND_ZERO
    uint32_t blendOp = 1; // D3DBLENDOP_ADD
    bool alphaTestEnable = false;
    uint32_t alphaFunc = 8; // D3DCMP_ALWAYS
    uint32_t alphaRef = 0;
    uint32_t colorWriteMask = 0x0F;
    bool scissorEnable = false;
    ScissorRectDesc scissorRect{};

    // Lighting
    bool lightingEnable = true;
    bool specularEnable = false;
    bool colorVertex = true;
    bool normalizeNormals = false;
    uint32_t ambientColor = 0;
    MaterialState material{};
    std::array<LightState, 8> lights{};

    // Fog
    bool fogEnable = false;
    uint32_t fogColor = 0;
    uint32_t fogMode = 0; // D3DFOG_NONE=0, EXP=1, EXP2=2, LINEAR=3
    float fogStart = 0.f;
    float fogEnd = 1.f;
    float fogDensity = 1.f;

    // Texture stages & samplers
    std::array<TextureStageState, 2> tss{};
    std::array<SamplerStateDesc, 2> samplers{};
    uint32_t textureFactor = 0xFFFFFFFF;
    std::array<TextureHandle, 2> boundTextures = {0, 0};
};

struct FrameStats {
    float fps = 0.f;
    float frameMs = 0.f;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t virtualWidth = 0;
    uint32_t virtualHeight = 0;
    bool borderless = false;
    uint32_t drawCalls3D = 0;
    uint32_t drawCallsUI = 0;
    uint32_t triangles3D = 0;
    uint32_t trianglesUI = 0;
    uint32_t activeTextureCount = 0;
    uint32_t msaaSamples = 1;
    uint32_t dxrTier = 0;
    uint32_t rtBlasCount = 0;
    uint32_t rtTlasInstances = 0;
    uint32_t rtDynamicLights = 0;
};

struct DebugOverrides {
    bool wireframe = false;
    bool show3D = true;
    bool showUI = true;
    bool vsync = false;
    uint32_t forceAnisotropy = 16;
    uint32_t msaaSamples = 4;
    bool disableLighting = false;
    bool disableFog = false;
    bool disableAlphaTest = false;

    bool hdrBloomEnabled = true;
    int32_t toneMapMode = 0; // 0=ACES Filmic, 1=Reinhard, 2=Neutral
    float bloomIntensity = 0.45f;
    float bloomThreshold = 0.85f;
    float bloomKnee = 0.50f;
    float additiveHdrBoost = 2.50f;
    float exposure = 1.00f;

    bool perPixelLighting = true;
    float specularStrength = 0.45f;
    float specularPower = 40.0f;
    float rimStrength = 0.28f;
    float rimPower = 3.50f;
    float microBumpStrength = 0.30f;

    bool rtEnabled = true;
    bool rtShadows = true;
    bool rtAO = true;
    bool rtReflections = true;
    bool rtDynamicLights = true;
    int32_t rtShadowSamples = 2;
    int32_t rtAOSamples = 2;
    int32_t rtDebugView = 0; // 0=Off, 1=Shadows, 2=RTAO, 3=Reflections, 4=RT Dyn Lights
    float rtShadowStrength = 0.85f;
    float rtShadowSoftness = 0.025f;
    float rtAOStrength = 0.65f;
    float rtAORadius = 15.0f;
    float rtReflectionStrength = 0.55f;
    float rtDynLightStrength = 1.00f;
};

struct TextureInfoEntry {
    TextureHandle handle = 0;
    uint32_t width = 0;
    uint32_t height = 0;
    uint32_t mipLevels = 0;
    RHIFormat format = RHIFormat::Unknown;
    std::string debugName;
};

class IRenderBackend {
public:
    virtual ~IRenderBackend() = default;

    virtual const char* GetBackendName() const = 0;
    virtual bool Init(HWND hwnd, uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight, bool windowed) = 0;
    virtual bool Resize(uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight, bool windowed) = 0;
    virtual void Shutdown() = 0;

    virtual BufferHandle CreateBuffer(const BufferDesc& desc, const void* initialData) = 0;
    virtual void UpdateBuffer(BufferHandle handle, uint32_t offset, uint32_t size, const void* data) = 0;
    virtual void DestroyBuffer(BufferHandle handle) = 0;

    virtual TextureHandle CreateTexture(const TextureDesc& desc) = 0;
    virtual void UpdateTextureMip(TextureHandle handle, uint32_t mip, const void* data, uint32_t rowPitch) = 0;
    virtual void SetTextureDebugName(TextureHandle handle, const char* name) = 0;
    virtual void DestroyTexture(TextureHandle handle) = 0;

    virtual void Clear(bool color, bool depth, bool stencil, uint32_t argb, float z, uint32_t s) = 0;
    virtual void BeginFrame() = 0;

    virtual void Draw(PrimitiveType prim, BufferHandle vb, uint32_t startVertex, uint32_t primCount, const FFPState& state) = 0;
    virtual void DrawIndexed(PrimitiveType prim, BufferHandle vb, BufferHandle ib, int32_t baseVertex, uint32_t startIndex, uint32_t primCount, const FFPState& state) = 0;
    virtual void DrawUser(PrimitiveType prim, const void* vdata, uint32_t vcount, uint32_t stride, const void* idata, uint32_t icount, bool index32, const FFPState& state) = 0;

    virtual void EndFrameAndPresent(const std::function<void()>& overlayCallback) = 0;

    virtual FrameStats GetStats() const = 0;
    virtual DebugOverrides& GetOverrides() = 0;
    virtual std::vector<TextureInfoEntry> GetTextureList() const = 0;

    // Escape hatches for ImGui backend init
    virtual void* GetNativeDevice() const = 0;
    virtual void* GetNativeContext() const = 0;
    virtual HWND  GetHWND() const = 0;

    // Backend-agnostic ImGui lifecycle
    virtual bool InitImGui() = 0;
    virtual void ShutdownImGui() = 0;
    virtual void BeginImGuiFrame() = 0;
    virtual void RenderImGuiDrawData(void* drawData) = 0;
};

} // namespace sw
