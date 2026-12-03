#pragma once

#include "../rhi/IRenderBackend.h"
#include "DX12ShaderCompiler.h"

#include <d3d12.h>
#include <wrl/client.h>
#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace sw {

class DX12Pipeline {
public:
    static constexpr uint32_t kMaxSamplers = 256;

    bool Init(ID3D12Device* device,
              HMODULE d3d12Mod,
              DX12ShaderCompiler& compiler,
              ID3D12DescriptorHeap* samplerHeap,
              uint32_t samplerDescInc,
              const std::string& shaderPath,
              bool enableDxr = false);
    void Shutdown();

    bool IsDxrEnabled() const { return m_dxrEnabled; }
    ID3D12RootSignature* GetRootSignature() const { return m_rootSig.Get(); }
    D3D12_VERTEX_BUFFER_VIEW GetDefaultAttrVBV() const;

    ID3D12PipelineState* GetOrCreatePSO(const FFPState& state,
                                        const DebugOverrides& overrides,
                                        PrimitiveType prim,
                                        DXGI_FORMAT rtvFormat,
                                        DXGI_FORMAT dsvFormat,
                                        uint32_t sampleCount);

    D3D12_GPU_DESCRIPTOR_HANDLE GetOrCreateSampler(const SamplerStateDesc& s, uint32_t forceAniso);

    static uint32_t GetTransformCBSize();
    static uint32_t GetLightingCBSize();
    static uint32_t GetPixelCBSize();

    static void FillConstantBuffers(const FFPState& state,
                                    const DebugOverrides& overrides,
                                    float vpWidth,
                                    float vpHeight,
                                    float vpMinZ,
                                    float vpMaxZ,
                                    void* outTransform,
                                    void* outLighting,
                                    void* outPixel,
                                    bool isFullViewport = true,
                                    bool allowHdrBoost = true);

private:
    struct PSOKey {
        uint32_t fvf = 0;
        uint8_t  topoType = 0;
        uint8_t  fillMode = 0;
        uint8_t  cullMode = 0;
        uint8_t  zEnable = 0;
        uint8_t  zWrite = 0;
        uint8_t  zFunc = 0;
        uint8_t  blendEnable = 0;
        uint8_t  srcBlend = 0;
        uint8_t  destBlend = 0;
        uint8_t  blendOp = 0;
        uint8_t  writeMask = 0x0F;
        uint8_t  sampleCount = 1;
        uint32_t rtvFormat = 0;
        uint32_t dsvFormat = 0;

        bool operator==(const PSOKey& o) const;
    };

    struct PSOKeyHash {
        size_t operator()(const PSOKey& k) const;
    };

    ID3D12Device*         m_device = nullptr;
    ID3D12DescriptorHeap* m_samplerHeap = nullptr;
    uint32_t              m_samplerDescInc = 0;
    uint32_t              m_nextSamplerSlot = 0;
    bool                  m_dxrEnabled = false;

    std::vector<uint8_t> m_vsBytecode;
    std::vector<uint8_t> m_psBytecode;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
    Microsoft::WRL::ComPtr<ID3D12Resource>      m_defaultAttrVB;

    std::unordered_map<PSOKey, Microsoft::WRL::ComPtr<ID3D12PipelineState>, PSOKeyHash> m_psos;
    std::unordered_map<uint64_t, D3D12_GPU_DESCRIPTOR_HANDLE>                           m_samplers;
};

} // namespace sw
