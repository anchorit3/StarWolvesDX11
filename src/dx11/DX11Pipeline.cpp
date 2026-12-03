#include "DX11Pipeline.h"
#include "../config/Logger.h"

#include <d3d9.h>
#include <d3dcompiler.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace sw {

namespace {

struct DefaultAttrVertex {
    float pos[4];
    float normal[3];
    uint32_t diffuse;
    uint32_t specular;
    float uv0[2];
    float uv1[2];
};

struct alignas(16) HLSLTransformCB {
    Matrix4x4 World;
    Matrix4x4 View;
    Matrix4x4 Proj;
    Matrix4x4 WorldViewProj;
    Matrix4x4 WorldInvTranspose;
    Matrix4x4 TexMatrix0;
    Matrix4x4 TexMatrix1;

    float Viewport[4];
    float ViewportOrigin[4];

    uint32_t IsXYZRHW;
    uint32_t HasNormal;
    uint32_t HasDiffuse;
    uint32_t HasSpecular;

    uint32_t NumTexCoords;
    uint32_t LightingEnable;
    uint32_t ColorVertex;
    uint32_t NormalizeNormals;

    uint32_t TexCoordIndex0;
    uint32_t TexCoordIndex1;
    uint32_t TexTransformFlags0;
    uint32_t TexTransformFlags1;

    uint32_t SpecularEnable;
    uint32_t FogEnableVS;
    uint32_t FogModeVS;
    uint32_t PerPixelLighting;
};

struct alignas(16) HLSLLightData {
    uint32_t Type;
    float Range;
    float Falloff;
    float Atten0;

    Float4 Diffuse;
    Float4 Specular;
    Float4 Ambient;
    Float4 Position;
    Float4 Direction;

    float Atten1;
    float Atten2;
    float Theta;
    float Phi;
};

struct alignas(16) HLSLLightingCB {
    Float4 GlobalAmbient;
    Float4 MatDiffuse;
    Float4 MatAmbient;
    Float4 MatSpecular;
    Float4 MatEmissive; // .w = Power
    Float4 CameraPosWorld;
    uint32_t ActiveLightMask;
    float PadLight[3];
    HLSLLightData Lights[8];
};

struct alignas(16) HLSLPixelCB {
    uint32_t TSSColorOp[4];
    uint32_t TSSColorArg1[4];
    uint32_t TSSColorArg2[4];
    uint32_t TSSAlphaOp[4];
    uint32_t TSSAlphaArg1[4];
    uint32_t TSSAlphaArg2[4];

    uint32_t HasTexture0;
    uint32_t HasTexture1;
    uint32_t AlphaTestEnable;
    uint32_t AlphaFunc;

    Float4 TextureFactor;
    Float4 FogColor;

    float AlphaRef;
    uint32_t FogEnablePS;
    uint32_t FogModePS;
    uint32_t SpecularEnablePS;

    float FogStart;
    float FogEnd;
    float FogDensity;
    uint32_t OverrideFlags;

    float HdrOutputGain;
    uint32_t PerPixelFlags;
    float SpecStrength;
    float SpecPower;

    float RimStrength;
    float RimPower;
    float BumpStrength;
    float PadLighting;
};

static_assert(sizeof(HLSLTransformCB) % 16 == 0);
static_assert(sizeof(HLSLLightingCB) % 16 == 0);
static_assert(sizeof(HLSLPixelCB) % 16 == 0);

Float4 ColorToFloat4(uint32_t argb) {
    return {
        ((argb >> 16) & 0xFF) / 255.0f,
        ((argb >> 8)  & 0xFF) / 255.0f,
        ((argb)       & 0xFF) / 255.0f,
        ((argb >> 24) & 0xFF) / 255.0f
    };
}

Matrix4x4 MulMatrix(const Matrix4x4& a, const Matrix4x4& b) {
    Matrix4x4 r{};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            r.m[i][j] = a.m[i][0] * b.m[0][j] +
                        a.m[i][1] * b.m[1][j] +
                        a.m[i][2] * b.m[2][j] +
                        a.m[i][3] * b.m[3][j];
        }
    }
    return r;
}

Matrix4x4 InverseTranspose3x3(const Matrix4x4& w) {
    const float a = w.m[0][0], b = w.m[0][1], c = w.m[0][2];
    const float d = w.m[1][0], e = w.m[1][1], f = w.m[1][2];
    const float g = w.m[2][0], h = w.m[2][1], i = w.m[2][2];

    const float c00 = e * i - f * h;
    const float c01 = -(d * i - f * g);
    const float c02 = d * h - e * g;
    const float c10 = -(b * i - c * h);
    const float c11 = a * i - c * g;
    const float c12 = -(a * h - b * g);
    const float c20 = b * f - c * e;
    const float c21 = -(a * f - c * d);
    const float c22 = a * e - b * d;

    const float det = a * c00 + b * c01 + c * c02;
    Matrix4x4 out{};
    if (std::fabs(det) < 1e-8f) {
        return out;
    }
    const float invDet = 1.0f / det;
    // Cofactor matrix divided by det IS already the inverse-transpose!
    out.m[0][0] = c00 * invDet; out.m[0][1] = c01 * invDet; out.m[0][2] = c02 * invDet;
    out.m[1][0] = c10 * invDet; out.m[1][1] = c11 * invDet; out.m[1][2] = c12 * invDet;
    out.m[2][0] = c20 * invDet; out.m[2][1] = c21 * invDet; out.m[2][2] = c22 * invDet;
    return out;
}

Float4 ExtractCameraPosWorld(const Matrix4x4& view) {
    // View = R * T -> camera world pos = -T * R^T (row-vector convention)
    // With orthonormal rotation: camPos = - (tx*r0 + ty*r1 + tz*r2)
    const float tx = view.m[3][0];
    const float ty = view.m[3][1];
    const float tz = view.m[3][2];
    return {
        -(tx * view.m[0][0] + ty * view.m[0][1] + tz * view.m[0][2]),
        -(tx * view.m[1][0] + ty * view.m[1][1] + tz * view.m[1][2]),
        -(tx * view.m[2][0] + ty * view.m[2][1] + tz * view.m[2][2]),
        1.0f
    };
}

D3D11_COMPARISON_FUNC ToD3D11Cmp(uint32_t cmp) {
    switch (cmp) {
    case D3DCMP_NEVER:        return D3D11_COMPARISON_NEVER;
    case D3DCMP_LESS:         return D3D11_COMPARISON_LESS;
    case D3DCMP_EQUAL:        return D3D11_COMPARISON_EQUAL;
    case D3DCMP_LESSEQUAL:    return D3D11_COMPARISON_LESS_EQUAL;
    case D3DCMP_GREATER:      return D3D11_COMPARISON_GREATER;
    case D3DCMP_NOTEQUAL:     return D3D11_COMPARISON_NOT_EQUAL;
    case D3DCMP_GREATEREQUAL: return D3D11_COMPARISON_GREATER_EQUAL;
    case D3DCMP_ALWAYS:       return D3D11_COMPARISON_ALWAYS;
    default:                  return D3D11_COMPARISON_LESS_EQUAL;
    }
}

D3D11_BLEND ToD3D11Blend(uint32_t b, bool isAlpha) {
    switch (b) {
    case D3DBLEND_ZERO:         return D3D11_BLEND_ZERO;
    case D3DBLEND_ONE:          return D3D11_BLEND_ONE;
    case D3DBLEND_SRCCOLOR:     return isAlpha ? D3D11_BLEND_SRC_ALPHA     : D3D11_BLEND_SRC_COLOR;
    case D3DBLEND_INVSRCCOLOR:  return isAlpha ? D3D11_BLEND_INV_SRC_ALPHA : D3D11_BLEND_INV_SRC_COLOR;
    case D3DBLEND_SRCALPHA:     return D3D11_BLEND_SRC_ALPHA;
    case D3DBLEND_INVSRCALPHA:  return D3D11_BLEND_INV_SRC_ALPHA;
    case D3DBLEND_DESTALPHA:    return D3D11_BLEND_DEST_ALPHA;
    case D3DBLEND_INVDESTALPHA: return D3D11_BLEND_INV_DEST_ALPHA;
    case D3DBLEND_DESTCOLOR:    return isAlpha ? D3D11_BLEND_DEST_ALPHA     : D3D11_BLEND_DEST_COLOR;
    case D3DBLEND_INVDESTCOLOR: return isAlpha ? D3D11_BLEND_INV_DEST_ALPHA : D3D11_BLEND_INV_DEST_COLOR;
    case D3DBLEND_SRCALPHASAT:  return D3D11_BLEND_SRC_ALPHA_SAT;
    default:                    return D3D11_BLEND_ONE;
    }
}

D3D11_BLEND_OP ToD3D11BlendOp(uint32_t op) {
    switch (op) {
    case D3DBLENDOP_ADD:         return D3D11_BLEND_OP_ADD;
    case D3DBLENDOP_SUBTRACT:    return D3D11_BLEND_OP_SUBTRACT;
    case D3DBLENDOP_REVSUBTRACT: return D3D11_BLEND_OP_REV_SUBTRACT;
    case D3DBLENDOP_MIN:         return D3D11_BLEND_OP_MIN;
    case D3DBLENDOP_MAX:         return D3D11_BLEND_OP_MAX;
    default:                     return D3D11_BLEND_OP_ADD;
    }
}

D3D11_TEXTURE_ADDRESS_MODE ToD3D11Addr(uint32_t a) {
    switch (a) {
    case D3DTADDRESS_WRAP:       return D3D11_TEXTURE_ADDRESS_WRAP;
    case D3DTADDRESS_MIRROR:     return D3D11_TEXTURE_ADDRESS_MIRROR;
    case D3DTADDRESS_CLAMP:      return D3D11_TEXTURE_ADDRESS_CLAMP;
    case D3DTADDRESS_BORDER:     return D3D11_TEXTURE_ADDRESS_BORDER;
    case D3DTADDRESS_MIRRORONCE: return D3D11_TEXTURE_ADDRESS_MIRROR_ONCE;
    default:                     return D3D11_TEXTURE_ADDRESS_WRAP;
    }
}

uint32_t GetTexCoordSizeBytes(uint32_t fvf, uint32_t coordIdx) {
    // D3DFVF_TEXCOORDSIZEn(CoordIndex): encoded at bits 16 + coordIdx*2
    uint32_t bits = (fvf >> (16 + coordIdx * 2)) & 0x3u;
    switch (bits) {
    case 0: return 8;  // D3DFVF_TEXCOORDSIZE2
    case 1: return 12; // D3DFVF_TEXCOORDSIZE3
    case 2: return 16; // D3DFVF_TEXCOORDSIZE4
    case 3: return 4;  // D3DFVF_TEXCOORDSIZE1
    }
    return 8;
}

} // namespace

bool DX11Pipeline::Init(ID3D11Device* device, ID3D11DeviceContext* context, const std::string& shaderPath) {
    m_device = device;
    m_ctx = context;

    std::wstring wpath(shaderPath.begin(), shaderPath.end());
    UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG)
    flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
    flags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif

    Microsoft::WRL::ComPtr<ID3DBlob> errBlob;
    HRESULT hr = D3DCompileFromFile(wpath.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                                    "VSMain", "vs_5_0", flags, 0, &m_vsBlob, &errBlob);
    if (FAILED(hr)) {
        SW_LOG_ERROR("D3DCompileFromFile VSMain failed (0x%08X) path='%s': %s",
                     hr, shaderPath.c_str(),
                     errBlob ? static_cast<const char*>(errBlob->GetBufferPointer()) : "no details");
        return false;
    }

    hr = m_device->CreateVertexShader(m_vsBlob->GetBufferPointer(), m_vsBlob->GetBufferSize(), nullptr, &m_vs);
    if (FAILED(hr)) {
        SW_LOG_ERROR("CreateVertexShader failed (0x%08X)", hr);
        return false;
    }

    Microsoft::WRL::ComPtr<ID3DBlob> psBlob;
    errBlob.Reset();
    hr = D3DCompileFromFile(wpath.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                            "PSMain", "ps_5_0", flags, 0, &psBlob, &errBlob);
    if (FAILED(hr)) {
        SW_LOG_ERROR("D3DCompileFromFile PSMain failed (0x%08X) path='%s': %s",
                     hr, shaderPath.c_str(),
                     errBlob ? static_cast<const char*>(errBlob->GetBufferPointer()) : "no details");
        return false;
    }

    hr = m_device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &m_ps);
    if (FAILED(hr)) {
        SW_LOG_ERROR("CreatePixelShader failed (0x%08X)", hr);
        return false;
    }

    auto makeCB = [&](UINT byteWidth, Microsoft::WRL::ComPtr<ID3D11Buffer>& out) {
        D3D11_BUFFER_DESC bd{};
        bd.ByteWidth = byteWidth;
        bd.Usage = D3D11_USAGE_DYNAMIC;
        bd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        return m_device->CreateBuffer(&bd, nullptr, &out);
    };

    if (FAILED(makeCB(sizeof(HLSLTransformCB), m_cbTransform)) ||
        FAILED(makeCB(sizeof(HLSLLightingCB),  m_cbLighting))  ||
        FAILED(makeCB(sizeof(HLSLPixelCB),     m_cbPixel))) {
        SW_LOG_ERROR("Failed to create DX11 constant buffers");
        return false;
    }

    // Default attributes buffer at slot 1 for missing FVF streams
    DefaultAttrVertex defVtx{};
    defVtx.pos[3] = 1.0f;
    defVtx.normal[2] = 1.0f;
    defVtx.diffuse = 0xFFFFFFFFu;
    defVtx.specular = 0x00000000u;

    D3D11_BUFFER_DESC defDesc{};
    defDesc.ByteWidth = sizeof(defVtx);
    defDesc.Usage = D3D11_USAGE_IMMUTABLE;
    defDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    D3D11_SUBRESOURCE_DATA defData{&defVtx, 0, 0};
    if (FAILED(m_device->CreateBuffer(&defDesc, &defData, &m_defaultAttrVB))) {
        SW_LOG_ERROR("Failed to create default attribute vertex buffer");
        return false;
    }

    // Dynamic vertex & index ring buffers
    D3D11_BUFFER_DESC vbDesc{};
    vbDesc.ByteWidth = m_dynVBSize;
    vbDesc.Usage = D3D11_USAGE_DYNAMIC;
    vbDesc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    vbDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(m_device->CreateBuffer(&vbDesc, nullptr, &m_dynVB))) {
        SW_LOG_ERROR("Failed to create dynamic vertex ring buffer");
        return false;
    }

    D3D11_BUFFER_DESC ibDesc{};
    ibDesc.ByteWidth = m_dynIBSize;
    ibDesc.Usage = D3D11_USAGE_DYNAMIC;
    ibDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
    ibDesc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(m_device->CreateBuffer(&ibDesc, nullptr, &m_dynIB))) {
        SW_LOG_ERROR("Failed to create dynamic index ring buffer");
        return false;
    }

    SW_LOG_INFO("DX11Pipeline initialized cleanly (shader='%s')", shaderPath.c_str());
    return true;
}

void DX11Pipeline::Shutdown() {
    m_inputLayouts.clear();
    m_rasterStates.clear();
    m_depthStates.clear();
    m_blendStates.clear();
    m_samplerStates.clear();
    m_dynIB.Reset();
    m_dynVB.Reset();
    m_defaultAttrVB.Reset();
    m_cbPixel.Reset();
    m_cbLighting.Reset();
    m_cbTransform.Reset();
    m_ps.Reset();
    m_vs.Reset();
    m_vsBlob.Reset();
    m_ctx = nullptr;
    m_device = nullptr;
}

bool DX11Pipeline::UploadDynamicVertices(const void* data, uint32_t sizeBytes, uint32_t& outOffset) {
    if (sizeBytes > m_dynVBSize) {
        return false;
    }
    D3D11_MAP mapType = D3D11_MAP_WRITE_NO_OVERWRITE;
    if (m_dynVBOffset + sizeBytes > m_dynVBSize) {
        m_dynVBOffset = 0;
        mapType = D3D11_MAP_WRITE_DISCARD;
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_ctx->Map(m_dynVB.Get(), 0, mapType, 0, &mapped))) {
        return false;
    }
    std::memcpy(static_cast<uint8_t*>(mapped.pData) + m_dynVBOffset, data, sizeBytes);
    m_ctx->Unmap(m_dynVB.Get(), 0);
    outOffset = m_dynVBOffset;
    m_dynVBOffset = (m_dynVBOffset + sizeBytes + 15u) & ~15u;
    return true;
}

bool DX11Pipeline::UploadDynamicIndices(const void* data, uint32_t sizeBytes, uint32_t& outOffset) {
    if (sizeBytes > m_dynIBSize) {
        return false;
    }
    D3D11_MAP mapType = D3D11_MAP_WRITE_NO_OVERWRITE;
    if (m_dynIBOffset + sizeBytes > m_dynIBSize) {
        m_dynIBOffset = 0;
        mapType = D3D11_MAP_WRITE_DISCARD;
    }
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(m_ctx->Map(m_dynIB.Get(), 0, mapType, 0, &mapped))) {
        return false;
    }
    std::memcpy(static_cast<uint8_t*>(mapped.pData) + m_dynIBOffset, data, sizeBytes);
    m_ctx->Unmap(m_dynIB.Get(), 0);
    outOffset = m_dynIBOffset;
    m_dynIBOffset = (m_dynIBOffset + sizeBytes + 15u) & ~15u;
    return true;
}

ID3D11InputLayout* DX11Pipeline::GetOrCreateInputLayout(uint32_t fvf) {
    auto it = m_inputLayouts.find(fvf);
    if (it != m_inputLayouts.end()) {
        return it->second.Get();
    }

    std::vector<D3D11_INPUT_ELEMENT_DESC> elems;
    UINT off = 0;

    auto addDefault = [&](const char* sem, UINT semIdx, DXGI_FORMAT fmt, UINT byteOff) {
        D3D11_INPUT_ELEMENT_DESC d{};
        d.SemanticName = sem;
        d.SemanticIndex = semIdx;
        d.Format = fmt;
        d.InputSlot = 1;
        d.AlignedByteOffset = byteOff;
        d.InputSlotClass = D3D11_INPUT_PER_INSTANCE_DATA;
        d.InstanceDataStepRate = 0;
        elems.push_back(d);
    };

    const uint32_t posMask = fvf & D3DFVF_POSITION_MASK;
    if (posMask == D3DFVF_XYZRHW) {
        elems.push_back({"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, off, D3D11_INPUT_PER_VERTEX_DATA, 0});
        off += 16;
    } else if (posMask == D3DFVF_XYZ) {
        elems.push_back({"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, off, D3D11_INPUT_PER_VERTEX_DATA, 0});
        off += 12;
    } else if (posMask >= D3DFVF_XYZB1 && posMask <= D3DFVF_XYZB5) {
        elems.push_back({"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, off, D3D11_INPUT_PER_VERTEX_DATA, 0});
        const uint32_t numWeights = ((posMask - D3DFVF_XYZB1) >> 1) + 1;
        off += 12 + numWeights * 4;
    } else {
        addDefault("POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, offsetof(DefaultAttrVertex, pos));
    }

    if (fvf & D3DFVF_NORMAL) {
        elems.push_back({"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, off, D3D11_INPUT_PER_VERTEX_DATA, 0});
        off += 12;
    } else {
        addDefault("NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, offsetof(DefaultAttrVertex, normal));
    }

    if (fvf & D3DFVF_PSIZE) {
        off += 4;
    }

    if (fvf & D3DFVF_DIFFUSE) {
        elems.push_back({"COLOR", 0, DXGI_FORMAT_B8G8R8A8_UNORM, 0, off, D3D11_INPUT_PER_VERTEX_DATA, 0});
        off += 4;
    } else {
        addDefault("COLOR", 0, DXGI_FORMAT_B8G8R8A8_UNORM, offsetof(DefaultAttrVertex, diffuse));
    }

    if (fvf & D3DFVF_SPECULAR) {
        elems.push_back({"COLOR", 1, DXGI_FORMAT_B8G8R8A8_UNORM, 0, off, D3D11_INPUT_PER_VERTEX_DATA, 0});
        off += 4;
    } else {
        addDefault("COLOR", 1, DXGI_FORMAT_B8G8R8A8_UNORM, offsetof(DefaultAttrVertex, specular));
    }

    const uint32_t texCount = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    if (texCount >= 1) {
        const uint32_t sz = GetTexCoordSizeBytes(fvf, 0);
        DXGI_FORMAT fmt = (sz == 4) ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32G32_FLOAT;
        elems.push_back({"TEXCOORD", 0, fmt, 0, off, D3D11_INPUT_PER_VERTEX_DATA, 0});
        off += sz;
    } else {
        addDefault("TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, offsetof(DefaultAttrVertex, uv0));
    }

    if (texCount >= 2) {
        const uint32_t sz = GetTexCoordSizeBytes(fvf, 1);
        DXGI_FORMAT fmt = (sz == 4) ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32G32_FLOAT;
        elems.push_back({"TEXCOORD", 1, fmt, 0, off, D3D11_INPUT_PER_VERTEX_DATA, 0});
        off += sz;
    } else {
        addDefault("TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, offsetof(DefaultAttrVertex, uv1));
    }

    Microsoft::WRL::ComPtr<ID3D11InputLayout> layout;
    HRESULT hr = m_device->CreateInputLayout(elems.data(), static_cast<UINT>(elems.size()),
                                             m_vsBlob->GetBufferPointer(), m_vsBlob->GetBufferSize(),
                                             &layout);
    if (FAILED(hr)) {
        SW_LOG_ERROR("CreateInputLayout failed for FVF=0x%08X (hr=0x%08X)", fvf, hr);
        return nullptr;
    }

    auto* raw = layout.Get();
    m_inputLayouts.emplace(fvf, std::move(layout));
    return raw;
}

ID3D11RasterizerState* DX11Pipeline::GetOrCreateRasterizerState(const FFPState& state, const DebugOverrides& overrides) {
    const uint32_t effectiveFill = overrides.wireframe ? D3DFILL_WIREFRAME : state.fillMode;
    const uint32_t key = (effectiveFill & 0x3u) | ((state.cullMode & 0x3u) << 2) |
                         ((state.scissorEnable ? 1u : 0u) << 4);
    auto it = m_rasterStates.find(key);
    if (it != m_rasterStates.end()) {
        return it->second.Get();
    }

    D3D11_RASTERIZER_DESC desc{};
    desc.FillMode = (effectiveFill == D3DFILL_WIREFRAME) ? D3D11_FILL_WIREFRAME : D3D11_FILL_SOLID;
    // D3D9 default front face is clockwise (FrontCounterClockwise = FALSE).
    // D3DCULL_NONE = 1, D3DCULL_CW = 2, D3DCULL_CCW = 3
    if (state.cullMode == D3DCULL_NONE) {
        desc.CullMode = D3D11_CULL_NONE;
        desc.FrontCounterClockwise = FALSE;
    } else if (state.cullMode == D3DCULL_CW) {
        desc.CullMode = D3D11_CULL_FRONT;
        desc.FrontCounterClockwise = FALSE;
    } else {
        desc.CullMode = D3D11_CULL_BACK;
        desc.FrontCounterClockwise = FALSE;
    }
    desc.DepthClipEnable = TRUE;
    desc.ScissorEnable = state.scissorEnable ? TRUE : FALSE;
    desc.MultisampleEnable = TRUE;
    desc.AntialiasedLineEnable = FALSE;

    Microsoft::WRL::ComPtr<ID3D11RasterizerState> rs;
    if (FAILED(m_device->CreateRasterizerState(&desc, &rs))) {
        return nullptr;
    }
    auto* raw = rs.Get();
    m_rasterStates.emplace(key, std::move(rs));
    return raw;
}

ID3D11DepthStencilState* DX11Pipeline::GetOrCreateDepthStencilState(const FFPState& state) {
    const bool isRHW = (state.fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW;
    const bool zEn = state.zEnable && !isRHW;
    const uint32_t key = (zEn ? 1u : 0u) |
                         ((state.zWriteEnable ? 1u : 0u) << 1) |
                         ((state.zFunc & 0xFu) << 2);
    auto it = m_depthStates.find(key);
    if (it != m_depthStates.end()) {
        return it->second.Get();
    }

    D3D11_DEPTH_STENCIL_DESC desc{};
    desc.DepthEnable = zEn ? TRUE : FALSE;
    desc.DepthWriteMask = state.zWriteEnable ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
    desc.DepthFunc = ToD3D11Cmp(state.zFunc);
    desc.StencilEnable = FALSE;

    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> dss;
    if (FAILED(m_device->CreateDepthStencilState(&desc, &dss))) {
        return nullptr;
    }
    auto* raw = dss.Get();
    m_depthStates.emplace(key, std::move(dss));
    return raw;
}

ID3D11BlendState* DX11Pipeline::GetOrCreateBlendState(const FFPState& state) {
    const uint64_t key = (state.alphaBlendEnable ? 1ull : 0ull) |
                         (static_cast<uint64_t>(state.srcBlend & 0xFu) << 1) |
                         (static_cast<uint64_t>(state.destBlend & 0xFu) << 5) |
                         (static_cast<uint64_t>(state.blendOp & 0x7u) << 9) |
                         (static_cast<uint64_t>(state.colorWriteMask & 0xFu) << 12);
    auto it = m_blendStates.find(key);
    if (it != m_blendStates.end()) {
        return it->second.Get();
    }

    D3D11_BLEND_DESC desc{};
    desc.RenderTarget[0].BlendEnable = state.alphaBlendEnable ? TRUE : FALSE;
    desc.RenderTarget[0].SrcBlend = ToD3D11Blend(state.srcBlend, false);
    desc.RenderTarget[0].DestBlend = ToD3D11Blend(state.destBlend, false);
    desc.RenderTarget[0].BlendOp = ToD3D11BlendOp(state.blendOp);
    desc.RenderTarget[0].SrcBlendAlpha = ToD3D11Blend(state.srcBlend, true);
    desc.RenderTarget[0].DestBlendAlpha = ToD3D11Blend(state.destBlend, true);
    desc.RenderTarget[0].BlendOpAlpha = ToD3D11BlendOp(state.blendOp);
    desc.RenderTarget[0].RenderTargetWriteMask = static_cast<UINT8>(state.colorWriteMask & 0x0Fu);

    Microsoft::WRL::ComPtr<ID3D11BlendState> bs;
    if (FAILED(m_device->CreateBlendState(&desc, &bs))) {
        return nullptr;
    }
    auto* raw = bs.Get();
    m_blendStates.emplace(key, std::move(bs));
    return raw;
}

ID3D11SamplerState* DX11Pipeline::GetOrCreateSamplerState(const SamplerStateDesc& s, uint32_t forceAniso) {
    const uint32_t effAniso = (forceAniso > 1u) ? forceAniso : s.maxAnisotropy;
    const uint64_t key = (static_cast<uint64_t>(s.addressU & 0x7u)) |
                         (static_cast<uint64_t>(s.addressV & 0x7u) << 3) |
                         (static_cast<uint64_t>(s.minFilter & 0x7u) << 6) |
                         (static_cast<uint64_t>(s.magFilter & 0x7u) << 9) |
                         (static_cast<uint64_t>(s.mipFilter & 0x7u) << 12) |
                         (static_cast<uint64_t>(effAniso & 0x1Fu) << 15);
    auto it = m_samplerStates.find(key);
    if (it != m_samplerStates.end()) {
        return it->second.Get();
    }

    D3D11_SAMPLER_DESC desc{};
    desc.AddressU = ToD3D11Addr(s.addressU);
    desc.AddressV = ToD3D11Addr(s.addressV);
    desc.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    desc.MaxAnisotropy = effAniso > 16 ? 16 : (effAniso < 1 ? 1 : effAniso);
    desc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    desc.MinLOD = 0.0f;
    desc.MaxLOD = D3D11_FLOAT32_MAX;

    if (effAniso > 1 && s.minFilter != D3DTEXF_POINT && s.magFilter != D3DTEXF_POINT) {
        desc.Filter = D3D11_FILTER_ANISOTROPIC;
    } else if (s.minFilter == D3DTEXF_POINT && s.magFilter == D3DTEXF_POINT) {
        desc.Filter = (s.mipFilter == D3DTEXF_LINEAR) ? D3D11_FILTER_MIN_MAG_POINT_MIP_LINEAR : D3D11_FILTER_MIN_MAG_MIP_POINT;
    } else {
        desc.Filter = (s.mipFilter == D3DTEXF_POINT || s.mipFilter == D3DTEXF_NONE)
                          ? D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT
                          : D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    }

    Microsoft::WRL::ComPtr<ID3D11SamplerState> samp;
    if (FAILED(m_device->CreateSamplerState(&desc, &samp))) {
        return nullptr;
    }
    auto* raw = samp.Get();
    m_samplerStates.emplace(key, std::move(samp));
    return raw;
}

bool DX11Pipeline::BindStateAndConstants(const FFPState& state, const DebugOverrides& overrides, uint32_t strideOverride,
                                         float vpScaleX, float vpScaleY) {
    ID3D11InputLayout* layout = GetOrCreateInputLayout(state.fvf);
    if (!layout) {
        return false;
    }
    m_ctx->IASetInputLayout(layout);

    // Bind default attribute stream at slot 1
    ID3D11Buffer* defBuf = m_defaultAttrVB.Get();
    UINT defStride = sizeof(DefaultAttrVertex);
    UINT defOffset = 0;
    m_ctx->IASetVertexBuffers(1, 1, &defBuf, &defStride, &defOffset);

    m_ctx->VSSetShader(m_vs.Get(), nullptr, 0);
    m_ctx->PSSetShader(m_ps.Get(), nullptr, 0);

    // Viewport & Scissor (virtual coords for shader XYZRHW -> NDC; physical coords for rasterizer)
    const float virtX = state.viewport.x;
    const float virtY = state.viewport.y;
    const float virtW = state.viewport.width  > 0.f ? state.viewport.width  : 1.f;
    const float virtH = state.viewport.height > 0.f ? state.viewport.height : 1.f;

    D3D11_VIEWPORT physVp{};
    physVp.TopLeftX = std::max(0.0f, virtX * vpScaleX);
    physVp.TopLeftY = std::max(0.0f, virtY * vpScaleY);
    physVp.Width    = std::max(1.0f, virtW * vpScaleX);
    physVp.Height   = std::max(1.0f, virtH * vpScaleY);
    physVp.MinDepth = state.viewport.minZ;
    physVp.MaxDepth = state.viewport.maxZ;
    m_ctx->RSSetViewports(1, &physVp);

    if (state.scissorEnable) {
        D3D11_RECT rc{
            static_cast<LONG>(std::lround(state.scissorRect.left   * vpScaleX)),
            static_cast<LONG>(std::lround(state.scissorRect.top    * vpScaleY)),
            static_cast<LONG>(std::lround(state.scissorRect.right  * vpScaleX)),
            static_cast<LONG>(std::lround(state.scissorRect.bottom * vpScaleY))
        };
        m_ctx->RSSetScissorRects(1, &rc);
    }

    m_ctx->RSSetState(GetOrCreateRasterizerState(state, overrides));
    m_ctx->OMSetDepthStencilState(GetOrCreateDepthStencilState(state), 0);
    const float blendFactor[4] = {0, 0, 0, 0};
    m_ctx->OMSetBlendState(GetOrCreateBlendState(state), blendFactor, 0xFFFFFFFFu);

    ID3D11SamplerState* samps[2] = {
        GetOrCreateSamplerState(state.samplers[0], overrides.forceAnisotropy),
        GetOrCreateSamplerState(state.samplers[1], overrides.forceAnisotropy)
    };
    m_ctx->PSSetSamplers(0, 2, samps);

    const bool isRHW = (state.fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW;
    const uint32_t texCount = (state.fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    const bool hasNormal = (state.fvf & D3DFVF_NORMAL) != 0;
    const bool litEnabled = state.lightingEnable && !overrides.disableLighting && !isRHW;
    const bool usePerPixel = overrides.perPixelLighting && litEnabled && hasNormal && (state.renderPass == RenderPass::Scene3D);
    const bool isAdditive = state.alphaBlendEnable && (state.destBlend == D3DBLEND_ONE);
    const bool enhancedMats = usePerPixel && !isAdditive;

    // Upload CBTransform
    {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(m_ctx->Map(m_cbTransform.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            auto* cb = static_cast<HLSLTransformCB*>(mapped.pData);
            cb->World = state.world;
            cb->View  = state.view;
            cb->Proj  = state.proj;
            cb->WorldViewProj = MulMatrix(MulMatrix(state.world, state.view), state.proj);
            cb->WorldInvTranspose = InverseTranspose3x3(state.world);
            cb->TexMatrix0 = state.texTransform[0];
            cb->TexMatrix1 = state.texTransform[1];

            cb->Viewport[0] = virtW;
            cb->Viewport[1] = virtH;
            cb->Viewport[2] = 1.0f / virtW;
            cb->Viewport[3] = 1.0f / virtH;

            cb->ViewportOrigin[0] = virtX;
            cb->ViewportOrigin[1] = virtY;
            cb->ViewportOrigin[2] = physVp.MinDepth;
            cb->ViewportOrigin[3] = physVp.MaxDepth;

            cb->IsXYZRHW = isRHW ? 1u : 0u;
            cb->HasNormal = hasNormal ? 1u : 0u;
            cb->HasDiffuse = (state.fvf & D3DFVF_DIFFUSE) ? 1u : 0u;
            cb->HasSpecular = (state.fvf & D3DFVF_SPECULAR) ? 1u : 0u;

            cb->NumTexCoords = texCount;
            cb->LightingEnable = litEnabled ? 1u : 0u;
            cb->ColorVertex = state.colorVertex ? 1u : 0u;
            cb->NormalizeNormals = state.normalizeNormals ? 1u : 0u;

            cb->TexCoordIndex0 = state.tss[0].texCoordIndex;
            cb->TexCoordIndex1 = state.tss[1].texCoordIndex;
            cb->TexTransformFlags0 = state.tss[0].texTransformFlags;
            cb->TexTransformFlags1 = state.tss[1].texTransformFlags;

            cb->SpecularEnable = state.specularEnable ? 1u : 0u;
            cb->FogEnableVS = (state.fogEnable && !isRHW && !overrides.disableFog) ? 1u : 0u;
            cb->FogModeVS = state.fogMode;
            cb->PerPixelLighting = usePerPixel ? 1u : 0u;
            m_ctx->Unmap(m_cbTransform.Get(), 0);
        }
    }

    // Upload CBLighting
    {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(m_ctx->Map(m_cbLighting.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            auto* cb = static_cast<HLSLLightingCB*>(mapped.pData);
            cb->GlobalAmbient = ColorToFloat4(state.ambientColor);
            cb->MatDiffuse  = state.material.diffuse;
            cb->MatAmbient  = state.material.ambient;
            cb->MatSpecular = state.material.specular;
            cb->MatEmissive = {
                state.material.emissive.x,
                state.material.emissive.y,
                state.material.emissive.z,
                state.material.power
            };
            cb->CameraPosWorld = ExtractCameraPosWorld(state.view);
            uint32_t mask = 0;
            for (uint32_t i = 0; i < 8; ++i) {
                const auto& src = state.lights[i];
                if (src.enabled) {
                    mask |= (1u << i);
                }
                cb->Lights[i].Type      = src.type;
                cb->Lights[i].Range     = src.range;
                cb->Lights[i].Falloff   = src.falloff;
                cb->Lights[i].Atten0    = src.atten0;
                cb->Lights[i].Diffuse   = src.diffuse;
                cb->Lights[i].Specular  = src.specular;
                cb->Lights[i].Ambient   = src.ambient;
                cb->Lights[i].Position  = src.position;
                cb->Lights[i].Direction = src.direction;
                cb->Lights[i].Atten1    = src.atten1;
                cb->Lights[i].Atten2    = src.atten2;
                cb->Lights[i].Theta     = src.theta;
                cb->Lights[i].Phi       = src.phi;
            }
            cb->ActiveLightMask = mask;
            m_ctx->Unmap(m_cbLighting.Get(), 0);
        }
    }

    // Upload CBPixel
    {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (SUCCEEDED(m_ctx->Map(m_cbPixel.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            auto* cb = static_cast<HLSLPixelCB*>(mapped.pData);
            std::memset(cb, 0, sizeof(*cb));
            cb->TSSColorOp[0]   = state.tss[0].colorOp;
            cb->TSSColorOp[1]   = state.tss[1].colorOp;
            cb->TSSColorArg1[0] = state.tss[0].colorArg1;
            cb->TSSColorArg1[1] = state.tss[1].colorArg1;
            cb->TSSColorArg2[0] = state.tss[0].colorArg2;
            cb->TSSColorArg2[1] = state.tss[1].colorArg2;
            cb->TSSAlphaOp[0]   = state.tss[0].alphaOp;
            cb->TSSAlphaOp[1]   = state.tss[1].alphaOp;
            cb->TSSAlphaArg1[0] = state.tss[0].alphaArg1;
            cb->TSSAlphaArg1[1] = state.tss[1].alphaArg1;
            cb->TSSAlphaArg2[0] = state.tss[0].alphaArg2;
            cb->TSSAlphaArg2[1] = state.tss[1].alphaArg2;

            cb->HasTexture0 = (state.boundTextures[0] != 0) ? 1u : 0u;
            cb->HasTexture1 = (state.boundTextures[1] != 0) ? 1u : 0u;
            cb->AlphaTestEnable = state.alphaTestEnable ? 1u : 0u;
            cb->AlphaFunc = state.alphaFunc;
            cb->TextureFactor = ColorToFloat4(state.textureFactor);
            cb->FogColor = ColorToFloat4(state.fogColor);
            cb->AlphaRef = (state.alphaRef & 0xFFu) / 255.0f;
            cb->FogEnablePS = (state.fogEnable && !isRHW) ? 1u : 0u;
            cb->FogModePS = state.fogMode;
            cb->SpecularEnablePS = state.specularEnable ? 1u : 0u;
            cb->FogStart = state.fogStart;
            cb->FogEnd = state.fogEnd;
            cb->FogDensity = state.fogDensity;
            cb->OverrideFlags = (overrides.disableFog ? 1u : 0u) | (overrides.disableAlphaTest ? 2u : 0u);
            cb->HdrOutputGain = (overrides.hdrBloomEnabled && isAdditive) ? overrides.additiveHdrBoost : 1.0f;
            cb->PerPixelFlags = (usePerPixel ? 1u : 0u) | (enhancedMats ? 2u : 0u);
            cb->SpecStrength = overrides.specularStrength;
            cb->SpecPower = overrides.specularPower;
            cb->RimStrength = overrides.rimStrength;
            cb->RimPower = overrides.rimPower;
            cb->BumpStrength = overrides.microBumpStrength;
            cb->PadLighting = 0.0f;
            m_ctx->Unmap(m_cbPixel.Get(), 0);
        }
    }

    ID3D11Buffer* vsCBs[2] = {m_cbTransform.Get(), m_cbLighting.Get()};
    m_ctx->VSSetConstantBuffers(0, 2, vsCBs);
    ID3D11Buffer* psCBs[2] = {m_cbLighting.Get(), m_cbPixel.Get()};
    m_ctx->PSSetConstantBuffers(1, 2, psCBs);

    (void)strideOverride;
    return true;
}

} // namespace sw
