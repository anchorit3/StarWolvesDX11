#include "DX12Pipeline.h"
#include "../config/Logger.h"

#include <d3d9.h>
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstring>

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
    Float4 MatEmissive;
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
    out.m[0][0] = c00 * invDet; out.m[0][1] = c01 * invDet; out.m[0][2] = c02 * invDet;
    out.m[1][0] = c10 * invDet; out.m[1][1] = c11 * invDet; out.m[1][2] = c12 * invDet;
    out.m[2][0] = c20 * invDet; out.m[2][1] = c21 * invDet; out.m[2][2] = c22 * invDet;
    return out;
}

Float4 ExtractCameraPosWorld(const Matrix4x4& view) {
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

D3D12_COMPARISON_FUNC ToD3D12Cmp(uint32_t cmp) {
    switch (cmp) {
    case D3DCMP_NEVER:        return D3D12_COMPARISON_FUNC_NEVER;
    case D3DCMP_LESS:         return D3D12_COMPARISON_FUNC_LESS;
    case D3DCMP_EQUAL:        return D3D12_COMPARISON_FUNC_EQUAL;
    case D3DCMP_LESSEQUAL:    return D3D12_COMPARISON_FUNC_LESS_EQUAL;
    case D3DCMP_GREATER:      return D3D12_COMPARISON_FUNC_GREATER;
    case D3DCMP_NOTEQUAL:     return D3D12_COMPARISON_FUNC_NOT_EQUAL;
    case D3DCMP_GREATEREQUAL: return D3D12_COMPARISON_FUNC_GREATER_EQUAL;
    case D3DCMP_ALWAYS:       return D3D12_COMPARISON_FUNC_ALWAYS;
    default:                  return D3D12_COMPARISON_FUNC_LESS_EQUAL;
    }
}

D3D12_BLEND ToD3D12Blend(uint32_t b, bool isAlpha) {
    switch (b) {
    case D3DBLEND_ZERO:         return D3D12_BLEND_ZERO;
    case D3DBLEND_ONE:          return D3D12_BLEND_ONE;
    case D3DBLEND_SRCCOLOR:     return isAlpha ? D3D12_BLEND_SRC_ALPHA     : D3D12_BLEND_SRC_COLOR;
    case D3DBLEND_INVSRCCOLOR:  return isAlpha ? D3D12_BLEND_INV_SRC_ALPHA : D3D12_BLEND_INV_SRC_COLOR;
    case D3DBLEND_SRCALPHA:     return D3D12_BLEND_SRC_ALPHA;
    case D3DBLEND_INVSRCALPHA:  return D3D12_BLEND_INV_SRC_ALPHA;
    case D3DBLEND_DESTALPHA:    return D3D12_BLEND_DEST_ALPHA;
    case D3DBLEND_INVDESTALPHA: return D3D12_BLEND_INV_DEST_ALPHA;
    case D3DBLEND_DESTCOLOR:    return isAlpha ? D3D12_BLEND_DEST_ALPHA     : D3D12_BLEND_DEST_COLOR;
    case D3DBLEND_INVDESTCOLOR: return isAlpha ? D3D12_BLEND_INV_DEST_ALPHA : D3D12_BLEND_INV_DEST_COLOR;
    case D3DBLEND_SRCALPHASAT:  return D3D12_BLEND_SRC_ALPHA_SAT;
    default:                    return D3D12_BLEND_ONE;
    }
}

D3D12_BLEND_OP ToD3D12BlendOp(uint32_t op) {
    switch (op) {
    case D3DBLENDOP_ADD:         return D3D12_BLEND_OP_ADD;
    case D3DBLENDOP_SUBTRACT:    return D3D12_BLEND_OP_SUBTRACT;
    case D3DBLENDOP_REVSUBTRACT: return D3D12_BLEND_OP_REV_SUBTRACT;
    case D3DBLENDOP_MIN:         return D3D12_BLEND_OP_MIN;
    case D3DBLENDOP_MAX:         return D3D12_BLEND_OP_MAX;
    default:                     return D3D12_BLEND_OP_ADD;
    }
}

D3D12_TEXTURE_ADDRESS_MODE ToD3D12Addr(uint32_t a) {
    switch (a) {
    case D3DTADDRESS_WRAP:       return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    case D3DTADDRESS_MIRROR:     return D3D12_TEXTURE_ADDRESS_MODE_MIRROR;
    case D3DTADDRESS_CLAMP:      return D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    case D3DTADDRESS_BORDER:     return D3D12_TEXTURE_ADDRESS_MODE_BORDER;
    case D3DTADDRESS_MIRRORONCE: return D3D12_TEXTURE_ADDRESS_MODE_MIRROR_ONCE;
    default:                     return D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    }
}

D3D12_PRIMITIVE_TOPOLOGY_TYPE ToD3D12TopoType(PrimitiveType prim) {
    switch (prim) {
    case PrimitiveType::PointList: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_POINT;
    case PrimitiveType::LineList:
    case PrimitiveType::LineStrip: return D3D12_PRIMITIVE_TOPOLOGY_TYPE_LINE;
    default:                       return D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    }
}

uint32_t GetTexCoordSizeBytes(uint32_t fvf, uint32_t coordIdx) {
    uint32_t bits = (fvf >> (16 + coordIdx * 2)) & 0x3u;
    switch (bits) {
    case 0: return 8;
    case 1: return 12;
    case 2: return 16;
    case 3: return 4;
    }
    return 8;
}

void BuildInputElementsForFVF(uint32_t fvf, std::vector<D3D12_INPUT_ELEMENT_DESC>& elems) {
    elems.clear();
    UINT off = 0;

    auto addDefault = [&](const char* sem, UINT semIdx, DXGI_FORMAT fmt, UINT byteOff) {
        D3D12_INPUT_ELEMENT_DESC d{};
        d.SemanticName = sem;
        d.SemanticIndex = semIdx;
        d.Format = fmt;
        d.InputSlot = 1;
        d.AlignedByteOffset = byteOff;
        d.InputSlotClass = D3D12_INPUT_CLASSIFICATION_PER_INSTANCE_DATA;
        d.InstanceDataStepRate = 0;
        elems.push_back(d);
    };

    const uint32_t posMask = fvf & D3DFVF_POSITION_MASK;
    if (posMask == D3DFVF_XYZRHW) {
        elems.push_back({"POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, off, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
        off += 16;
    } else if (posMask == D3DFVF_XYZ) {
        elems.push_back({"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, off, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
        off += 12;
    } else if (posMask >= D3DFVF_XYZB1 && posMask <= D3DFVF_XYZB5) {
        elems.push_back({"POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, off, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
        const uint32_t numWeights = ((posMask - D3DFVF_XYZB1) >> 1) + 1;
        off += 12 + numWeights * 4;
    } else {
        addDefault("POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, offsetof(DefaultAttrVertex, pos));
    }

    if (fvf & D3DFVF_NORMAL) {
        elems.push_back({"NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, off, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
        off += 12;
    } else {
        addDefault("NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, offsetof(DefaultAttrVertex, normal));
    }

    if (fvf & D3DFVF_PSIZE) {
        off += 4;
    }

    if (fvf & D3DFVF_DIFFUSE) {
        elems.push_back({"COLOR", 0, DXGI_FORMAT_B8G8R8A8_UNORM, 0, off, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
        off += 4;
    } else {
        addDefault("COLOR", 0, DXGI_FORMAT_B8G8R8A8_UNORM, offsetof(DefaultAttrVertex, diffuse));
    }

    if (fvf & D3DFVF_SPECULAR) {
        elems.push_back({"COLOR", 1, DXGI_FORMAT_B8G8R8A8_UNORM, 0, off, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
        off += 4;
    } else {
        addDefault("COLOR", 1, DXGI_FORMAT_B8G8R8A8_UNORM, offsetof(DefaultAttrVertex, specular));
    }

    const uint32_t texCount = (fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    if (texCount >= 1) {
        const uint32_t sz = GetTexCoordSizeBytes(fvf, 0);
        DXGI_FORMAT fmt = (sz == 4) ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32G32_FLOAT;
        elems.push_back({"TEXCOORD", 0, fmt, 0, off, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
        off += sz;
    } else {
        addDefault("TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, offsetof(DefaultAttrVertex, uv0));
    }

    if (texCount >= 2) {
        const uint32_t sz = GetTexCoordSizeBytes(fvf, 1);
        DXGI_FORMAT fmt = (sz == 4) ? DXGI_FORMAT_R32_FLOAT : DXGI_FORMAT_R32G32_FLOAT;
        elems.push_back({"TEXCOORD", 1, fmt, 0, off, D3D12_INPUT_CLASSIFICATION_PER_VERTEX_DATA, 0});
        off += sz;
    } else {
        addDefault("TEXCOORD", 1, DXGI_FORMAT_R32G32_FLOAT, offsetof(DefaultAttrVertex, uv1));
    }
}

} // namespace

bool DX12Pipeline::PSOKey::operator==(const PSOKey& o) const {
    return std::memcmp(this, &o, sizeof(PSOKey)) == 0;
}

size_t DX12Pipeline::PSOKeyHash::operator()(const PSOKey& k) const {
    const auto* bytes = reinterpret_cast<const uint8_t*>(&k);
    size_t h = 2166136261u;
    for (size_t i = 0; i < sizeof(PSOKey); ++i) {
        h ^= bytes[i];
        h *= 16777619u;
    }
    return h;
}

bool DX12Pipeline::Init(ID3D12Device* device,
                        HMODULE d3d12Mod,
                        DX12ShaderCompiler& compiler,
                        ID3D12DescriptorHeap* samplerHeap,
                        uint32_t samplerDescInc,
                        const std::string& shaderPath,
                        bool enableDxr) {
    if (!device || !d3d12Mod || !samplerHeap) return false;
    m_device = device;
    m_samplerHeap = samplerHeap;
    m_samplerDescInc = samplerDescInc;
    m_nextSamplerSlot = 0;
    m_dxrEnabled = enableDxr && compiler.HasDXC();

    if (!compiler.CompileShader(shaderPath, "VSMain", "vs_6_5", "vs_5_0", m_vsBytecode)) {
        SW_LOG_ERROR("DX12Pipeline: failed to compile VSMain from '%s'", shaderPath.c_str());
        return false;
    }

    if (m_dxrEnabled) {
        std::vector<std::wstring> dxrDefs = { L"SW_ENABLE_DXR=1" };
        if (!compiler.CompileShader(shaderPath, "PSMain", "ps_6_5", nullptr, m_psBytecode, dxrDefs)) {
            SW_LOG_ERROR("DX12Pipeline: PSMain SM 6.5 DXR compile failed; falling back to non-DXR shader");
            m_dxrEnabled = false;
        }
    }
    if (!m_dxrEnabled) {
        if (!compiler.CompileShader(shaderPath, "PSMain", "ps_6_5", "ps_5_0", m_psBytecode)) {
            SW_LOG_ERROR("DX12Pipeline: failed to compile PSMain from '%s'", shaderPath.c_str());
            return false;
        }
    }

    // Build Root Signature:
    // 0: CBV b0 (VS), 1: CBV b1 (ALL), 2: CBV b2 (PS),
    // 3: SRV t0 (PS), 4: SRV t1 (PS), 5: Sampler s0 (PS), 6: Sampler s1 (PS)
    // When DXR enabled:
    // 7: SRV t2 (PS, TLAS), 8: SRV t3 (PS, RTInstanceMeta), 9: CBV b3 (PS, CBRayTracing)
    D3D12_DESCRIPTOR_RANGE srvRange0{};
    srvRange0.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRange0.NumDescriptors = 1;
    srvRange0.BaseShaderRegister = 0;

    D3D12_DESCRIPTOR_RANGE srvRange1{};
    srvRange1.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srvRange1.NumDescriptors = 1;
    srvRange1.BaseShaderRegister = 1;

    D3D12_DESCRIPTOR_RANGE sampRange0{};
    sampRange0.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
    sampRange0.NumDescriptors = 1;
    sampRange0.BaseShaderRegister = 0;

    D3D12_DESCRIPTOR_RANGE sampRange1{};
    sampRange1.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SAMPLER;
    sampRange1.NumDescriptors = 1;
    sampRange1.BaseShaderRegister = 1;

    D3D12_ROOT_PARAMETER params[10]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[0].Descriptor.ShaderRegister = 0;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_VERTEX;

    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[1].Descriptor.ShaderRegister = 1;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;

    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[2].Descriptor.ShaderRegister = 2;
    params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    params[3].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[3].DescriptorTable = {1, &srvRange0};
    params[3].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    params[4].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[4].DescriptorTable = {1, &srvRange1};
    params[4].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    params[5].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[5].DescriptorTable = {1, &sampRange0};
    params[5].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    params[6].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[6].DescriptorTable = {1, &sampRange1};
    params[6].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    params[7].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[7].Descriptor.ShaderRegister = 2;
    params[7].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    params[8].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
    params[8].Descriptor.ShaderRegister = 3;
    params[8].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    params[9].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
    params[9].Descriptor.ShaderRegister = 3;
    params[9].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters = m_dxrEnabled ? 10u : 7u;
    rsDesc.pParameters = params;
    rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT;

    auto fnSerialize = reinterpret_cast<PFN_D3D12_SERIALIZE_ROOT_SIGNATURE>(
        GetProcAddress(d3d12Mod, "D3D12SerializeRootSignature"));
    if (!fnSerialize) {
        SW_LOG_ERROR("DX12Pipeline: missing D3D12SerializeRootSignature");
        return false;
    }

    Microsoft::WRL::ComPtr<ID3DBlob> rsBlob;
    Microsoft::WRL::ComPtr<ID3DBlob> rsErr;
    HRESULT hr = fnSerialize(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr);
    if (FAILED(hr) || !rsBlob) {
        SW_LOG_ERROR("DX12Pipeline: D3D12SerializeRootSignature failed (0x%08X): %s",
                     hr, rsErr ? static_cast<const char*>(rsErr->GetBufferPointer()) : "unknown");
        return false;
    }

    hr = m_device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(),
                                       __uuidof(ID3D12RootSignature),
                                       reinterpret_cast<void**>(m_rootSig.GetAddressOf()));
    if (FAILED(hr)) {
        SW_LOG_ERROR("DX12Pipeline: CreateRootSignature failed (0x%08X)", hr);
        return false;
    }

    // Upload heap 1-vertex buffer for missing FVF attributes (slot 1)
    DefaultAttrVertex defVtx{};
    defVtx.pos[3] = 1.0f;
    defVtx.normal[2] = 1.0f;
    defVtx.diffuse = 0xFFFFFFFFu;
    defVtx.specular = 0x00000000u;

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_UPLOAD;

    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    rd.Width = sizeof(DefaultAttrVertex);
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.SampleDesc.Count = 1;
    rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

    hr = m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                           D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                           __uuidof(ID3D12Resource),
                                           reinterpret_cast<void**>(m_defaultAttrVB.GetAddressOf()));
    if (FAILED(hr)) {
        SW_LOG_ERROR("DX12Pipeline: CreateCommittedResource(defaultAttrVB) failed (0x%08X)", hr);
        return false;
    }

    void* mapped = nullptr;
    D3D12_RANGE readRange{0, 0};
    if (SUCCEEDED(m_defaultAttrVB->Map(0, &readRange, &mapped))) {
        std::memcpy(mapped, &defVtx, sizeof(defVtx));
        m_defaultAttrVB->Unmap(0, nullptr);
    }

    SW_LOG_INFO("DX12Pipeline initialized cleanly (shader='%s')", shaderPath.c_str());
    return true;
}

void DX12Pipeline::Shutdown() {
    m_psos.clear();
    m_samplers.clear();
    m_defaultAttrVB.Reset();
    m_rootSig.Reset();
    m_vsBytecode.clear();
    m_psBytecode.clear();
    m_samplerHeap = nullptr;
    m_device = nullptr;
}

D3D12_VERTEX_BUFFER_VIEW DX12Pipeline::GetDefaultAttrVBV() const {
    D3D12_VERTEX_BUFFER_VIEW vbv{};
    if (m_defaultAttrVB) {
        vbv.BufferLocation = m_defaultAttrVB->GetGPUVirtualAddress();
        vbv.SizeInBytes = sizeof(DefaultAttrVertex);
        vbv.StrideInBytes = sizeof(DefaultAttrVertex);
    }
    return vbv;
}

ID3D12PipelineState* DX12Pipeline::GetOrCreatePSO(const FFPState& state,
                                                  const DebugOverrides& overrides,
                                                  PrimitiveType prim,
                                                  DXGI_FORMAT rtvFormat,
                                                  DXGI_FORMAT dsvFormat,
                                                  uint32_t sampleCount) {
    const uint32_t effectiveFill = overrides.wireframe ? D3DFILL_WIREFRAME : state.fillMode;
    const bool isRHW = (state.fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW;
    const bool zEn = state.zEnable && !isRHW;
    const D3D12_PRIMITIVE_TOPOLOGY_TYPE topo = ToD3D12TopoType(prim);

    PSOKey key{};
    key.fvf         = state.fvf;
    key.topoType    = static_cast<uint8_t>(topo);
    key.fillMode    = static_cast<uint8_t>(effectiveFill & 0x3u);
    key.cullMode    = static_cast<uint8_t>(state.cullMode & 0x3u);
    key.zEnable     = zEn ? 1u : 0u;
    key.zWrite      = state.zWriteEnable ? 1u : 0u;
    key.zFunc       = static_cast<uint8_t>(state.zFunc & 0xFu);
    key.blendEnable = state.alphaBlendEnable ? 1u : 0u;
    key.srcBlend    = static_cast<uint8_t>(state.srcBlend & 0xFu);
    key.destBlend   = static_cast<uint8_t>(state.destBlend & 0xFu);
    key.blendOp     = static_cast<uint8_t>(state.blendOp & 0x7u);
    key.writeMask   = static_cast<uint8_t>(state.colorWriteMask & 0xFu);
    key.sampleCount = static_cast<uint8_t>(std::max(1u, sampleCount));
    key.rtvFormat   = static_cast<uint32_t>(rtvFormat);
    key.dsvFormat   = static_cast<uint32_t>(dsvFormat);

    auto it = m_psos.find(key);
    if (it != m_psos.end()) {
        return it->second.Get();
    }

    std::vector<D3D12_INPUT_ELEMENT_DESC> elems;
    BuildInputElementsForFVF(state.fvf, elems);

    D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
    pso.pRootSignature = m_rootSig.Get();
    pso.VS = {m_vsBytecode.data(), m_vsBytecode.size()};
    pso.PS = {m_psBytecode.data(), m_psBytecode.size()};
    pso.InputLayout = {elems.data(), static_cast<UINT>(elems.size())};

    pso.RasterizerState.FillMode = (effectiveFill == D3DFILL_WIREFRAME) ? D3D12_FILL_MODE_WIREFRAME : D3D12_FILL_MODE_SOLID;
    if (state.cullMode == D3DCULL_NONE) {
        pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    } else if (state.cullMode == D3DCULL_CW) {
        pso.RasterizerState.CullMode = D3D12_CULL_MODE_FRONT;
    } else {
        pso.RasterizerState.CullMode = D3D12_CULL_MODE_BACK;
    }
    pso.RasterizerState.FrontCounterClockwise = FALSE;
    pso.RasterizerState.DepthClipEnable = TRUE;
    pso.RasterizerState.MultisampleEnable = (sampleCount > 1) ? TRUE : FALSE;

    pso.DepthStencilState.DepthEnable = zEn ? TRUE : FALSE;
    pso.DepthStencilState.DepthWriteMask = state.zWriteEnable ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
    pso.DepthStencilState.DepthFunc = ToD3D12Cmp(state.zFunc);
    pso.DepthStencilState.StencilEnable = FALSE;

    pso.BlendState.AlphaToCoverageEnable = FALSE;
    pso.BlendState.IndependentBlendEnable = FALSE;
    pso.BlendState.RenderTarget[0].BlendEnable = state.alphaBlendEnable ? TRUE : FALSE;
    pso.BlendState.RenderTarget[0].SrcBlend = ToD3D12Blend(state.srcBlend, false);
    pso.BlendState.RenderTarget[0].DestBlend = ToD3D12Blend(state.destBlend, false);
    pso.BlendState.RenderTarget[0].BlendOp = ToD3D12BlendOp(state.blendOp);
    pso.BlendState.RenderTarget[0].SrcBlendAlpha = ToD3D12Blend(state.srcBlend, true);
    pso.BlendState.RenderTarget[0].DestBlendAlpha = ToD3D12Blend(state.destBlend, true);
    pso.BlendState.RenderTarget[0].BlendOpAlpha = ToD3D12BlendOp(state.blendOp);
    pso.BlendState.RenderTarget[0].LogicOpEnable = FALSE;
    pso.BlendState.RenderTarget[0].RenderTargetWriteMask = static_cast<UINT8>(state.colorWriteMask & 0x0Fu);

    pso.SampleMask = UINT_MAX;
    pso.PrimitiveTopologyType = topo;
    pso.NumRenderTargets = 1;
    pso.RTVFormats[0] = rtvFormat;
    pso.DSVFormat = dsvFormat;
    pso.SampleDesc.Count = std::max(1u, sampleCount);
    pso.SampleDesc.Quality = 0;

    Microsoft::WRL::ComPtr<ID3D12PipelineState> built;
    HRESULT hr = m_device->CreateGraphicsPipelineState(&pso, __uuidof(ID3D12PipelineState),
                                                       reinterpret_cast<void**>(built.GetAddressOf()));
    if (FAILED(hr)) {
        SW_LOG_ERROR("DX12 CreateGraphicsPipelineState failed (FVF=0x%08X fmt=%u msaa=%u hr=0x%08X)",
                     state.fvf, static_cast<uint32_t>(rtvFormat), sampleCount, hr);
        return nullptr;
    }

    auto* raw = built.Get();
    m_psos.emplace(key, std::move(built));
    return raw;
}

D3D12_GPU_DESCRIPTOR_HANDLE DX12Pipeline::GetOrCreateSampler(const SamplerStateDesc& s, uint32_t forceAniso) {
    const uint32_t effAniso = (forceAniso > 1u) ? forceAniso : s.maxAnisotropy;
    const uint64_t key = (static_cast<uint64_t>(s.addressU & 0x7u)) |
                         (static_cast<uint64_t>(s.addressV & 0x7u) << 3) |
                         (static_cast<uint64_t>(s.minFilter & 0x7u) << 6) |
                         (static_cast<uint64_t>(s.magFilter & 0x7u) << 9) |
                         (static_cast<uint64_t>(s.mipFilter & 0x7u) << 12) |
                         (static_cast<uint64_t>(effAniso & 0x1Fu) << 15);
    auto it = m_samplers.find(key);
    if (it != m_samplers.end()) {
        return it->second;
    }

    if (m_nextSamplerSlot >= kMaxSamplers) {
        return m_samplerHeap->GetGPUDescriptorHandleForHeapStart();
    }

    D3D12_SAMPLER_DESC desc{};
    desc.AddressU = ToD3D12Addr(s.addressU);
    desc.AddressV = ToD3D12Addr(s.addressV);
    desc.AddressW = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
    desc.MaxAnisotropy = effAniso > 16 ? 16 : (effAniso < 1 ? 1 : effAniso);
    desc.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    desc.MinLOD = 0.0f;
    desc.MaxLOD = D3D12_FLOAT32_MAX;

    if (effAniso > 1 && s.minFilter != D3DTEXF_POINT && s.magFilter != D3DTEXF_POINT) {
        desc.Filter = D3D12_FILTER_ANISOTROPIC;
    } else if (s.minFilter == D3DTEXF_POINT && s.magFilter == D3DTEXF_POINT) {
        desc.Filter = (s.mipFilter == D3DTEXF_LINEAR) ? D3D12_FILTER_MIN_MAG_POINT_MIP_LINEAR : D3D12_FILTER_MIN_MAG_MIP_POINT;
    } else {
        desc.Filter = (s.mipFilter == D3DTEXF_POINT || s.mipFilter == D3DTEXF_NONE)
                          ? D3D12_FILTER_MIN_MAG_LINEAR_MIP_POINT
                          : D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    }

    const uint32_t slot = m_nextSamplerSlot++;
    D3D12_CPU_DESCRIPTOR_HANDLE cpu = m_samplerHeap->GetCPUDescriptorHandleForHeapStart();
    cpu.ptr += static_cast<SIZE_T>(slot) * m_samplerDescInc;
    m_device->CreateSampler(&desc, cpu);

    D3D12_GPU_DESCRIPTOR_HANDLE gpu = m_samplerHeap->GetGPUDescriptorHandleForHeapStart();
    gpu.ptr += static_cast<UINT64>(slot) * m_samplerDescInc;
    m_samplers.emplace(key, gpu);
    return gpu;
}

uint32_t DX12Pipeline::GetTransformCBSize() { return (sizeof(HLSLTransformCB) + 255u) & ~255u; }
uint32_t DX12Pipeline::GetLightingCBSize()  { return (sizeof(HLSLLightingCB) + 255u) & ~255u; }
uint32_t DX12Pipeline::GetPixelCBSize()     { return (sizeof(HLSLPixelCB) + 255u) & ~255u; }

void DX12Pipeline::FillConstantBuffers(const FFPState& state,
                                       const DebugOverrides& overrides,
                                       float vpWidth,
                                       float vpHeight,
                                       float vpMinZ,
                                       float vpMaxZ,
                                       void* outTransform,
                                       void* outLighting,
                                       void* outPixel,
                                       bool isFullViewport,
                                       bool allowHdrBoost) {
    const float virtX = state.viewport.x;
    const float virtY = state.viewport.y;
    const float virtW = vpWidth > 0.f ? vpWidth : 1.f;
    const float virtH = vpHeight > 0.f ? vpHeight : 1.f;

    const bool isRHW = (state.fvf & D3DFVF_POSITION_MASK) == D3DFVF_XYZRHW;
    const uint32_t texCount = (state.fvf & D3DFVF_TEXCOUNT_MASK) >> D3DFVF_TEXCOUNT_SHIFT;
    const bool hasNormal = (state.fvf & D3DFVF_NORMAL) != 0;
    const bool litEnabled = state.lightingEnable && !overrides.disableLighting && !isRHW;
    const bool usePerPixel = overrides.perPixelLighting && litEnabled && hasNormal && (state.renderPass == RenderPass::Scene3D);
    const bool isAdditive = state.alphaBlendEnable && (state.destBlend == D3DBLEND_ONE);
    const bool enhancedMats = usePerPixel && !isAdditive;
    const bool allowRT = enhancedMats && isFullViewport;

    {
        auto* cb = static_cast<HLSLTransformCB*>(outTransform);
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
        cb->ViewportOrigin[2] = vpMinZ;
        cb->ViewportOrigin[3] = vpMaxZ;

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
    }

    {
        auto* cb = static_cast<HLSLLightingCB*>(outLighting);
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
        cb->PadLight[0] = cb->PadLight[1] = cb->PadLight[2] = 0.0f;
    }

    {
        auto* cb = static_cast<HLSLPixelCB*>(outPixel);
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
        cb->HdrOutputGain = (overrides.hdrBloomEnabled && isAdditive && allowHdrBoost) ? overrides.additiveHdrBoost : 1.0f;
        cb->PerPixelFlags = (usePerPixel ? 1u : 0u) | (enhancedMats ? 2u : 0u) | (allowRT ? 4u : 0u);
        cb->SpecStrength = overrides.specularStrength;
        cb->SpecPower = overrides.specularPower;
        cb->RimStrength = overrides.rimStrength;
        cb->RimPower = overrides.rimPower;
        cb->BumpStrength = overrides.microBumpStrength;
        cb->PadLighting = 0.0f;
    }
}

} // namespace sw
