#pragma once

#include "../rhi/IRenderBackend.h"

#include <d3d11.h>
#include <wrl/client.h>
#include <cstdint>
#include <unordered_map>

namespace sw {

class DX11Pipeline {
public:
    bool Init(ID3D11Device* device, ID3D11DeviceContext* context, const std::string& shaderPath);
    void Shutdown();

    bool BindStateAndConstants(const FFPState& state, const DebugOverrides& overrides, uint32_t strideOverride,
                               float vpScaleX = 1.0f, float vpScaleY = 1.0f);

    // Dynamic ring buffers for UP draws & triangle fan index expansion
    bool UploadDynamicVertices(const void* data, uint32_t sizeBytes, uint32_t& outOffset);
    bool UploadDynamicIndices(const void* data, uint32_t sizeBytes, uint32_t& outOffset);
    ID3D11Buffer* GetDynamicVB() const { return m_dynVB.Get(); }
    ID3D11Buffer* GetDynamicIB() const { return m_dynIB.Get(); }

private:
    ID3D11InputLayout* GetOrCreateInputLayout(uint32_t fvf);
    ID3D11RasterizerState* GetOrCreateRasterizerState(const FFPState& state, const DebugOverrides& overrides);
    ID3D11DepthStencilState* GetOrCreateDepthStencilState(const FFPState& state);
    ID3D11BlendState* GetOrCreateBlendState(const FFPState& state);
    ID3D11SamplerState* GetOrCreateSamplerState(const SamplerStateDesc& desc, uint32_t forceAniso);

    ID3D11Device* m_device = nullptr;
    ID3D11DeviceContext* m_ctx = nullptr;

    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vs;
    Microsoft::WRL::ComPtr<ID3D11PixelShader>  m_ps;
    Microsoft::WRL::ComPtr<ID3DBlob>           m_vsBlob;

    Microsoft::WRL::ComPtr<ID3D11Buffer> m_cbTransform;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_cbLighting;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_cbPixel;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_defaultAttrVB;

    // Dynamic upload ring buffers
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_dynVB;
    Microsoft::WRL::ComPtr<ID3D11Buffer> m_dynIB;
    uint32_t m_dynVBSize = 4 * 1024 * 1024;
    uint32_t m_dynIBSize = 2 * 1024 * 1024;
    uint32_t m_dynVBOffset = 0;
    uint32_t m_dynIBOffset = 0;

    std::unordered_map<uint32_t, Microsoft::WRL::ComPtr<ID3D11InputLayout>>      m_inputLayouts;
    std::unordered_map<uint32_t, Microsoft::WRL::ComPtr<ID3D11RasterizerState>>  m_rasterStates;
    std::unordered_map<uint32_t, Microsoft::WRL::ComPtr<ID3D11DepthStencilState>> m_depthStates;
    std::unordered_map<uint64_t, Microsoft::WRL::ComPtr<ID3D11BlendState>>       m_blendStates;
    std::unordered_map<uint64_t, Microsoft::WRL::ComPtr<ID3D11SamplerState>>     m_samplerStates;
};

} // namespace sw
