#include "DX12PostProcess.h"
#include "../config/Logger.h"

#include <algorithm>
#include <vector>

namespace sw {

namespace {

struct HLSLPostCB {
    float TexelSize[2];
    float BloomThreshold;
    float BloomKnee;

    float BloomIntensity;
    float Exposure;
    uint32_t ToneMapMode;
    float FilterRadius;
};

static_assert(sizeof(HLSLPostCB) == 32);

} // namespace

bool DX12PostProcess::Init(ID3D12Device* device,
                           HMODULE d3d12Mod,
                           DX12ShaderCompiler& compiler,
                           ID3D12DescriptorHeap* rtvHeap,
                           uint32_t rtvBaseSlot,
                           uint32_t rtvDescInc,
                           ID3D12DescriptorHeap* srvHeap,
                           uint32_t srvBaseSlot,
                           uint32_t srvDescInc,
                           DXGI_FORMAT backBufferFormat,
                           const std::string& shaderPath) {
    m_ready = false;
    m_device = device;
    m_backBufferFormat = backBufferFormat;
    if (!m_device || !d3d12Mod || !rtvHeap || !srvHeap) return false;

    D3D12_CPU_DESCRIPTOR_HANDLE rtvStart = rtvHeap->GetCPUDescriptorHandleForHeapStart();
    D3D12_CPU_DESCRIPTOR_HANDLE srvCpuStart = srvHeap->GetCPUDescriptorHandleForHeapStart();
    D3D12_GPU_DESCRIPTOR_HANDLE srvGpuStart = srvHeap->GetGPUDescriptorHandleForHeapStart();
    for (uint32_t i = 0; i < kNumBloomMips; ++i) {
        m_mips[i].rtvCpu.ptr = rtvStart.ptr + static_cast<SIZE_T>(rtvBaseSlot + i) * rtvDescInc;
        m_mips[i].srvCpu.ptr = srvCpuStart.ptr + static_cast<SIZE_T>(srvBaseSlot + i) * srvDescInc;
        m_mips[i].srvGpu.ptr = srvGpuStart.ptr + static_cast<UINT64>(srvBaseSlot + i) * srvDescInc;
    }

    std::vector<uint8_t> vsBytecode, psPre, psDown, psUp, psComp, psPass;
    if (!compiler.CompileShader(shaderPath, "VSFullscreen",  "vs_6_5", "vs_5_0", vsBytecode) ||
        !compiler.CompileShader(shaderPath, "PSPrefilter",   "ps_6_5", "ps_5_0", psPre) ||
        !compiler.CompileShader(shaderPath, "PSDownsample",  "ps_6_5", "ps_5_0", psDown) ||
        !compiler.CompileShader(shaderPath, "PSUpsample",    "ps_6_5", "ps_5_0", psUp) ||
        !compiler.CompileShader(shaderPath, "PSComposite",   "ps_6_5", "ps_5_0", psComp) ||
        !compiler.CompileShader(shaderPath, "PSPassthrough", "ps_6_5", "ps_5_0", psPass)) {
        SW_LOG_ERROR("DX12PostProcess: shader compilation failed ('%s')", shaderPath.c_str());
        return false;
    }

    D3D12_DESCRIPTOR_RANGE srv0Range{};
    srv0Range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srv0Range.NumDescriptors = 1;
    srv0Range.BaseShaderRegister = 0;

    D3D12_DESCRIPTOR_RANGE srv1Range{};
    srv1Range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    srv1Range.NumDescriptors = 1;
    srv1Range.BaseShaderRegister = 1;

    D3D12_ROOT_PARAMETER params[3]{};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.ShaderRegister = 0;
    params[0].Constants.Num32BitValues = sizeof(HLSLPostCB) / 4u;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable = {1, &srv0Range};
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    params[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[2].DescriptorTable = {1, &srv1Range};
    params[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_STATIC_SAMPLER_DESC staticSamp{};
    staticSamp.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    staticSamp.AddressU = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    staticSamp.AddressV = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    staticSamp.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    staticSamp.ComparisonFunc = D3D12_COMPARISON_FUNC_NEVER;
    staticSamp.MaxLOD = D3D12_FLOAT32_MAX;
    staticSamp.ShaderRegister = 0;
    staticSamp.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;

    D3D12_ROOT_SIGNATURE_DESC rsDesc{};
    rsDesc.NumParameters = static_cast<UINT>(std::size(params));
    rsDesc.pParameters = params;
    rsDesc.NumStaticSamplers = 1;
    rsDesc.pStaticSamplers = &staticSamp;
    rsDesc.Flags = D3D12_ROOT_SIGNATURE_FLAG_NONE;

    auto fnSerialize = reinterpret_cast<PFN_D3D12_SERIALIZE_ROOT_SIGNATURE>(
        GetProcAddress(d3d12Mod, "D3D12SerializeRootSignature"));
    if (!fnSerialize) return false;

    Microsoft::WRL::ComPtr<ID3DBlob> rsBlob;
    Microsoft::WRL::ComPtr<ID3DBlob> rsErr;
    HRESULT hr = fnSerialize(&rsDesc, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &rsErr);
    if (FAILED(hr) || !rsBlob) {
        SW_LOG_ERROR("DX12PostProcess: D3D12SerializeRootSignature failed (0x%08X)", hr);
        return false;
    }

    hr = m_device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(),
                                       __uuidof(ID3D12RootSignature),
                                       reinterpret_cast<void**>(m_rootSig.GetAddressOf()));
    if (FAILED(hr)) {
        SW_LOG_ERROR("DX12PostProcess: CreateRootSignature failed (0x%08X)", hr);
        return false;
    }

    auto makePSO = [&](const std::vector<uint8_t>& psBytecode,
                       DXGI_FORMAT rtvFormat,
                       bool additive,
                       Microsoft::WRL::ComPtr<ID3D12PipelineState>& outPSO) -> bool {
        D3D12_GRAPHICS_PIPELINE_STATE_DESC pso{};
        pso.pRootSignature = m_rootSig.Get();
        pso.VS = {vsBytecode.data(), vsBytecode.size()};
        pso.PS = {psBytecode.data(), psBytecode.size()};

        pso.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
        pso.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
        pso.RasterizerState.DepthClipEnable = FALSE;

        pso.DepthStencilState.DepthEnable = FALSE;
        pso.DepthStencilState.DepthWriteMask = D3D12_DEPTH_WRITE_MASK_ZERO;
        pso.DepthStencilState.StencilEnable = FALSE;

        pso.BlendState.RenderTarget[0].BlendEnable = additive ? TRUE : FALSE;
        pso.BlendState.RenderTarget[0].SrcBlend = D3D12_BLEND_ONE;
        pso.BlendState.RenderTarget[0].DestBlend = additive ? D3D12_BLEND_ONE : D3D12_BLEND_ZERO;
        pso.BlendState.RenderTarget[0].BlendOp = D3D12_BLEND_OP_ADD;
        pso.BlendState.RenderTarget[0].SrcBlendAlpha = D3D12_BLEND_ONE;
        pso.BlendState.RenderTarget[0].DestBlendAlpha = additive ? D3D12_BLEND_ONE : D3D12_BLEND_ZERO;
        pso.BlendState.RenderTarget[0].BlendOpAlpha = D3D12_BLEND_OP_ADD;
        pso.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;

        pso.SampleMask = UINT_MAX;
        pso.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
        pso.NumRenderTargets = 1;
        pso.RTVFormats[0] = rtvFormat;
        pso.SampleDesc.Count = 1;

        HRESULT phr = m_device->CreateGraphicsPipelineState(&pso, __uuidof(ID3D12PipelineState),
                                                            reinterpret_cast<void**>(outPSO.GetAddressOf()));
        if (FAILED(phr)) {
            SW_LOG_ERROR("DX12PostProcess: CreateGraphicsPipelineState failed (0x%08X)", phr);
            return false;
        }
        return true;
    };

    if (!makePSO(psPre,  DXGI_FORMAT_R16G16B16A16_FLOAT, false, m_psoPrefilter)  ||
        !makePSO(psDown, DXGI_FORMAT_R16G16B16A16_FLOAT, false, m_psoDownsample) ||
        !makePSO(psUp,   DXGI_FORMAT_R16G16B16A16_FLOAT, true,  m_psoUpsample)   ||
        !makePSO(psComp, m_backBufferFormat,             false, m_psoComposite)  ||
        !makePSO(psPass, m_backBufferFormat,             false, m_psoPassthrough)) {
        return false;
    }

    m_ready = true;
    SW_LOG_INFO("DX12PostProcess initialized cleanly (shader='%s')", shaderPath.c_str());
    return true;
}

bool DX12PostProcess::Resize(uint32_t width, uint32_t height) {
    for (auto& m : m_mips) {
        m.tex.Reset();
        m.width = 0;
        m.height = 0;
        m.state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    }
    if (!m_device || width == 0 || height == 0) return false;

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;

    uint32_t mw = std::max(1u, width >> 1);
    uint32_t mh = std::max(1u, height >> 1);
    for (uint32_t i = 0; i < kNumBloomMips; ++i) {
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = mw;
        rd.Height = mh;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        rd.SampleDesc.Count = 1;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

        D3D12_CLEAR_VALUE cv{};
        cv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;

        HRESULT hr = m_device->CreateCommittedResource(
            &hp, D3D12_HEAP_FLAG_NONE, &rd,
            D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, &cv,
            __uuidof(ID3D12Resource), reinterpret_cast<void**>(m_mips[i].tex.GetAddressOf()));
        if (FAILED(hr) || !m_mips[i].tex) {
            SW_LOG_ERROR("DX12PostProcess: failed creating Bloom mip %u (%ux%u, hr=0x%08X)", i, mw, mh, hr);
            return false;
        }

        m_device->CreateRenderTargetView(m_mips[i].tex.Get(), nullptr, m_mips[i].rtvCpu);
        m_device->CreateShaderResourceView(m_mips[i].tex.Get(), nullptr, m_mips[i].srvCpu);

        m_mips[i].width = mw;
        m_mips[i].height = mh;
        m_mips[i].state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;

        mw = std::max(1u, mw >> 1);
        mh = std::max(1u, mh >> 1);
    }
    return true;
}

void DX12PostProcess::Shutdown() {
    for (auto& m : m_mips) {
        m.tex.Reset();
    }
    m_psoPassthrough.Reset();
    m_psoComposite.Reset();
    m_psoUpsample.Reset();
    m_psoDownsample.Reset();
    m_psoPrefilter.Reset();
    m_rootSig.Reset();
    m_ready = false;
}

void DX12PostProcess::TransitionMip(ID3D12GraphicsCommandList* cmd, uint32_t idx, D3D12_RESOURCE_STATES newState) {
    if (m_mips[idx].state == newState || !m_mips[idx].tex) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = m_mips[idx].tex.Get();
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = m_mips[idx].state;
    b.Transition.StateAfter = newState;
    cmd->ResourceBarrier(1, &b);
    m_mips[idx].state = newState;
}

void DX12PostProcess::PushConstants(ID3D12GraphicsCommandList* cmd, uint32_t srcW, uint32_t srcH,
                                    const DebugOverrides& ov, float filterRadius) {
    HLSLPostCB cb{};
    cb.TexelSize[0] = 1.0f / static_cast<float>(std::max(1u, srcW));
    cb.TexelSize[1] = 1.0f / static_cast<float>(std::max(1u, srcH));
    cb.BloomThreshold = ov.bloomThreshold;
    cb.BloomKnee      = ov.bloomKnee;
    cb.BloomIntensity = ov.bloomIntensity;
    cb.Exposure       = ov.exposure;
    cb.ToneMapMode    = static_cast<uint32_t>(std::clamp(ov.toneMapMode, 0, 2));
    cb.FilterRadius   = filterRadius;
    cmd->SetGraphicsRoot32BitConstants(0, sizeof(HLSLPostCB) / 4u, &cb, 0);
}

void DX12PostProcess::Execute(ID3D12GraphicsCommandList* cmd,
                              D3D12_GPU_DESCRIPTOR_HANDLE hdrSrvGpu,
                              D3D12_CPU_DESCRIPTOR_HANDLE backBufferRtv,
                              uint32_t width,
                              uint32_t height,
                              const DebugOverrides& ov) {
    if (!m_ready || !cmd || width == 0 || height == 0) return;

    cmd->SetGraphicsRootSignature(m_rootSig.Get());
    cmd->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

    auto setVPScissor = [&](uint32_t w, uint32_t h) {
        D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
        D3D12_RECT rc{0, 0, static_cast<LONG>(w), static_cast<LONG>(h)};
        cmd->RSSetViewports(1, &vp);
        cmd->RSSetScissorRects(1, &rc);
    };

    if (!ov.hdrBloomEnabled || !m_mips[0].tex) {
        cmd->OMSetRenderTargets(1, &backBufferRtv, FALSE, nullptr);
        setVPScissor(width, height);
        cmd->SetPipelineState(m_psoPassthrough.Get());
        cmd->SetGraphicsRootDescriptorTable(1, hdrSrvGpu);
        cmd->DrawInstanced(3, 1, 0, 0);
        return;
    }

    // 1. Prefilter (HDR -> mip 0)
    TransitionMip(cmd, 0, D3D12_RESOURCE_STATE_RENDER_TARGET);
    cmd->OMSetRenderTargets(1, &m_mips[0].rtvCpu, FALSE, nullptr);
    setVPScissor(m_mips[0].width, m_mips[0].height);
    PushConstants(cmd, width, height, ov, 1.0f);
    cmd->SetPipelineState(m_psoPrefilter.Get());
    cmd->SetGraphicsRootDescriptorTable(1, hdrSrvGpu);
    cmd->DrawInstanced(3, 1, 0, 0);

    // 2. Downsample chain (mip i-1 -> mip i)
    cmd->SetPipelineState(m_psoDownsample.Get());
    for (uint32_t i = 1; i < kNumBloomMips; ++i) {
        TransitionMip(cmd, i - 1, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        TransitionMip(cmd, i,     D3D12_RESOURCE_STATE_RENDER_TARGET);
        cmd->OMSetRenderTargets(1, &m_mips[i].rtvCpu, FALSE, nullptr);
        setVPScissor(m_mips[i].width, m_mips[i].height);
        PushConstants(cmd, m_mips[i - 1].width, m_mips[i - 1].height, ov, 1.0f);
        cmd->SetGraphicsRootDescriptorTable(1, m_mips[i - 1].srvGpu);
        cmd->DrawInstanced(3, 1, 0, 0);
    }

    // 3. Upsample chain (mip i+1 -> mip i with additive blend)
    cmd->SetPipelineState(m_psoUpsample.Get());
    for (int i = static_cast<int>(kNumBloomMips) - 2; i >= 0; --i) {
        const uint32_t srcIdx = static_cast<uint32_t>(i + 1);
        const uint32_t dstIdx = static_cast<uint32_t>(i);
        TransitionMip(cmd, srcIdx, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        TransitionMip(cmd, dstIdx, D3D12_RESOURCE_STATE_RENDER_TARGET);
        cmd->OMSetRenderTargets(1, &m_mips[dstIdx].rtvCpu, FALSE, nullptr);
        setVPScissor(m_mips[dstIdx].width, m_mips[dstIdx].height);
        PushConstants(cmd, m_mips[srcIdx].width, m_mips[srcIdx].height, ov, 1.0f);
        cmd->SetGraphicsRootDescriptorTable(1, m_mips[srcIdx].srvGpu);
        cmd->DrawInstanced(3, 1, 0, 0);
    }

    // 4. Composite (HDR + bloom mip 0 -> backbuffer)
    TransitionMip(cmd, 0, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
    cmd->OMSetRenderTargets(1, &backBufferRtv, FALSE, nullptr);
    setVPScissor(width, height);
    PushConstants(cmd, width, height, ov, 1.0f);
    cmd->SetPipelineState(m_psoComposite.Get());
    cmd->SetGraphicsRootDescriptorTable(1, hdrSrvGpu);
    cmd->SetGraphicsRootDescriptorTable(2, m_mips[0].srvGpu);
    cmd->DrawInstanced(3, 1, 0, 0);
}

} // namespace sw
