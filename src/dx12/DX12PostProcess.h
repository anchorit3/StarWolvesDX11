#pragma once

#include "../rhi/IRenderBackend.h"
#include "DX12ShaderCompiler.h"

#include <d3d12.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <string>

namespace sw {

class DX12PostProcess {
public:
    static constexpr uint32_t kNumBloomMips = 5;

    bool Init(ID3D12Device* device,
              HMODULE d3d12Mod,
              DX12ShaderCompiler& compiler,
              ID3D12DescriptorHeap* rtvHeap,
              uint32_t rtvBaseSlot,
              uint32_t rtvDescInc,
              ID3D12DescriptorHeap* srvHeap,
              uint32_t srvBaseSlot,
              uint32_t srvDescInc,
              DXGI_FORMAT backBufferFormat,
              const std::string& shaderPath);

    bool Resize(uint32_t width, uint32_t height);
    void Shutdown();

    bool IsReady() const { return m_ready; }

    void Execute(ID3D12GraphicsCommandList* cmd,
                 D3D12_GPU_DESCRIPTOR_HANDLE hdrSrvGpu,
                 D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv,
                 uint32_t width,
                 uint32_t height,
                 const DebugOverrides& ov);

private:
    struct BloomMip {
        uint32_t width = 0;
        uint32_t height = 0;
        Microsoft::WRL::ComPtr<ID3D12Resource> tex;
        D3D12_RESOURCE_STATES       state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
        D3D12_CPU_DESCRIPTOR_HANDLE rtvCpu{};
        D3D12_CPU_DESCRIPTOR_HANDLE srvCpu{};
        D3D12_GPU_DESCRIPTOR_HANDLE srvGpu{};
    };

    void TransitionMip(ID3D12GraphicsCommandList* cmd, uint32_t idx, D3D12_RESOURCE_STATES newState);
    void PushConstants(ID3D12GraphicsCommandList* cmd, uint32_t srcW, uint32_t srcH, const DebugOverrides& ov, float filterRadius);

    ID3D12Device* m_device = nullptr;
    DXGI_FORMAT   m_backBufferFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
    bool          m_ready = false;

    Microsoft::WRL::ComPtr<ID3D12RootSignature> m_rootSig;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoPrefilter;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoDownsample;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoUpsample;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoComposite;
    Microsoft::WRL::ComPtr<ID3D12PipelineState> m_psoPassthrough;

    std::array<BloomMip, kNumBloomMips> m_mips{};
};

} // namespace sw
