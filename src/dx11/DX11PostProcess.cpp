#include "DX11PostProcess.h"
#include "../config/Logger.h"

#include <d3dcompiler.h>
#include <algorithm>
#include <cstring>

namespace sw {

namespace {

struct alignas(16) HLSLPostCB {
    float TexelSize[2];
    float BloomThreshold;
    float BloomKnee;

    float BloomIntensity;
    float Exposure;
    uint32_t ToneMapMode;
    float FilterRadius;
};

static_assert(sizeof(HLSLPostCB) == 32);

bool CompileShader(const std::wstring& wpath, const char* entry, const char* target,
                   UINT flags, Microsoft::WRL::ComPtr<ID3DBlob>& outBlob) {
    Microsoft::WRL::ComPtr<ID3DBlob> err;
    HRESULT hr = D3DCompileFromFile(wpath.c_str(), nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE,
                                    entry, target, flags, 0, &outBlob, &err);
    if (FAILED(hr)) {
        SW_LOG_ERROR("D3DCompileFromFile(%s, %s) failed (0x%08X): %s",
                     entry, target, hr,
                     err ? static_cast<const char*>(err->GetBufferPointer()) : "no details");
        return false;
    }
    return true;
}

} // namespace

bool DX11PostProcess::Init(ID3D11Device* device, ID3D11DeviceContext* context, const std::string& shaderPath) {
    m_device = device;
    m_ctx = context;
    m_ready = false;

    if (!m_device || !m_ctx) return false;

    std::wstring wpath(shaderPath.begin(), shaderPath.end());
    UINT flags = D3DCOMPILE_ENABLE_STRICTNESS;
#if defined(_DEBUG)
    flags |= D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION;
#else
    flags |= D3DCOMPILE_OPTIMIZATION_LEVEL3;
#endif

    Microsoft::WRL::ComPtr<ID3DBlob> blob;
    if (!CompileShader(wpath, "VSFullscreen", "vs_5_0", flags, blob) ||
        FAILED(m_device->CreateVertexShader(blob->GetBufferPointer(), blob->GetBufferSize(), nullptr, &m_vsFullscreen))) {
        return false;
    }

    auto makePS = [&](const char* entry, Microsoft::WRL::ComPtr<ID3D11PixelShader>& outPS) -> bool {
        Microsoft::WRL::ComPtr<ID3DBlob> psBlob;
        if (!CompileShader(wpath, entry, "ps_5_0", flags, psBlob)) return false;
        HRESULT hr = m_device->CreatePixelShader(psBlob->GetBufferPointer(), psBlob->GetBufferSize(), nullptr, &outPS);
        if (FAILED(hr)) {
            SW_LOG_ERROR("CreatePixelShader(%s) failed (0x%08X)", entry, hr);
            return false;
        }
        return true;
    };

    if (!makePS("PSPrefilter",   m_psPrefilter)   ||
        !makePS("PSDownsample",  m_psDownsample)  ||
        !makePS("PSUpsample",    m_psUpsample)    ||
        !makePS("PSComposite",   m_psComposite)   ||
        !makePS("PSPassthrough", m_psPassthrough)) {
        return false;
    }

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = sizeof(HLSLPostCB);
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(m_device->CreateBuffer(&cbd, nullptr, &m_cbPost))) return false;

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(m_device->CreateSamplerState(&sd, &m_sampLinearClamp))) return false;

    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = FALSE;
    rd.ScissorEnable = FALSE;
    if (FAILED(m_device->CreateRasterizerState(&rd, &m_rsNoCull))) return false;

    D3D11_DEPTH_STENCIL_DESC dsd{};
    dsd.DepthEnable = FALSE;
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dsd.StencilEnable = FALSE;
    if (FAILED(m_device->CreateDepthStencilState(&dsd, &m_dssDisable))) return false;

    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = FALSE;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(m_device->CreateBlendState(&bd, &m_bsOpaque))) return false;

    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    if (FAILED(m_device->CreateBlendState(&bd, &m_bsAdditive))) return false;

    m_ready = true;
    SW_LOG_INFO("DX11PostProcess initialized cleanly (shader='%s')", shaderPath.c_str());
    return true;
}

bool DX11PostProcess::Resize(uint32_t width, uint32_t height) {
    for (auto& m : m_mips) {
        m.srv.Reset();
        m.rtv.Reset();
        m.tex.Reset();
        m.width = 0;
        m.height = 0;
    }
    if (!m_device || width == 0 || height == 0) return false;

    uint32_t mw = std::max(1u, width >> 1);
    uint32_t mh = std::max(1u, height >> 1);
    for (uint32_t i = 0; i < kNumBloomMips; ++i) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = mw;
        td.Height = mh;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R11G11B10_FLOAT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;

        if (FAILED(m_device->CreateTexture2D(&td, nullptr, &m_mips[i].tex)) ||
            FAILED(m_device->CreateRenderTargetView(m_mips[i].tex.Get(), nullptr, &m_mips[i].rtv)) ||
            FAILED(m_device->CreateShaderResourceView(m_mips[i].tex.Get(), nullptr, &m_mips[i].srv))) {
            SW_LOG_ERROR("Failed creating Bloom mip %u (%ux%u)", i, mw, mh);
            return false;
        }
        m_mips[i].width = mw;
        m_mips[i].height = mh;
        mw = std::max(1u, mw >> 1);
        mh = std::max(1u, mh >> 1);
    }
    return true;
}

void DX11PostProcess::Shutdown() {
    for (auto& m : m_mips) {
        m.srv.Reset();
        m.rtv.Reset();
        m.tex.Reset();
    }
    m_bsAdditive.Reset();
    m_bsOpaque.Reset();
    m_dssDisable.Reset();
    m_rsNoCull.Reset();
    m_sampLinearClamp.Reset();
    m_cbPost.Reset();
    m_psPassthrough.Reset();
    m_psComposite.Reset();
    m_psUpsample.Reset();
    m_psDownsample.Reset();
    m_psPrefilter.Reset();
    m_vsFullscreen.Reset();
    m_ready = false;
}

void DX11PostProcess::UpdateCB(uint32_t srcW, uint32_t srcH, const DebugOverrides& ov, float filterRadius) {
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (SUCCEEDED(m_ctx->Map(m_cbPost.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
        auto* cb = static_cast<HLSLPostCB*>(mapped.pData);
        cb->TexelSize[0] = 1.0f / static_cast<float>(std::max(1u, srcW));
        cb->TexelSize[1] = 1.0f / static_cast<float>(std::max(1u, srcH));
        cb->BloomThreshold = ov.bloomThreshold;
        cb->BloomKnee      = ov.bloomKnee;
        cb->BloomIntensity = ov.bloomIntensity;
        cb->Exposure       = ov.exposure;
        cb->ToneMapMode    = static_cast<uint32_t>(std::clamp(ov.toneMapMode, 0, 2));
        cb->FilterRadius   = filterRadius;
        m_ctx->Unmap(m_cbPost.Get(), 0);
    }
}

void DX11PostProcess::Execute(ID3D11ShaderResourceView* hdrSrv,
                              ID3D11RenderTargetView* backBufferRtv,
                              uint32_t width,
                              uint32_t height,
                              const DebugOverrides& ov) {
    if (!m_ready || !hdrSrv || !backBufferRtv || width == 0 || height == 0) {
        return;
    }

    ID3D11ShaderResourceView* nullSrvs[2] = {nullptr, nullptr};
    m_ctx->OMSetRenderTargets(0, nullptr, nullptr);
    m_ctx->PSSetShaderResources(0, 2, nullSrvs);

    m_ctx->IASetInputLayout(nullptr);
    m_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    m_ctx->VSSetShader(m_vsFullscreen.Get(), nullptr, 0);
    m_ctx->RSSetState(m_rsNoCull.Get());
    m_ctx->OMSetDepthStencilState(m_dssDisable.Get(), 0);

    ID3D11SamplerState* samp = m_sampLinearClamp.Get();
    m_ctx->PSSetSamplers(0, 1, &samp);
    ID3D11Buffer* cb = m_cbPost.Get();
    m_ctx->PSSetConstantBuffers(0, 1, &cb);

    const float blendFactor[4] = {0, 0, 0, 0};

    auto setVP = [&](uint32_t w, uint32_t h) {
        D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(w), static_cast<float>(h), 0.0f, 1.0f};
        m_ctx->RSSetViewports(1, &vp);
    };

    if (!ov.hdrBloomEnabled || !m_mips[0].rtv) {
        m_ctx->OMSetBlendState(m_bsOpaque.Get(), blendFactor, 0xFFFFFFFFu);
        m_ctx->OMSetRenderTargets(1, &backBufferRtv, nullptr);
        setVP(width, height);
        m_ctx->PSSetShader(m_psPassthrough.Get(), nullptr, 0);
        m_ctx->PSSetShaderResources(0, 1, &hdrSrv);
        m_ctx->Draw(3, 0);
        m_ctx->PSSetShaderResources(0, 2, nullSrvs);
        m_ctx->OMSetRenderTargets(0, nullptr, nullptr);
        return;
    }

    // 1. Prefilter (HDR full-res -> bloom mip 0)
    m_ctx->OMSetBlendState(m_bsOpaque.Get(), blendFactor, 0xFFFFFFFFu);
    m_ctx->OMSetRenderTargets(1, m_mips[0].rtv.GetAddressOf(), nullptr);
    setVP(m_mips[0].width, m_mips[0].height);
    UpdateCB(width, height, ov, 1.0f);
    m_ctx->PSSetShader(m_psPrefilter.Get(), nullptr, 0);
    m_ctx->PSSetShaderResources(0, 1, &hdrSrv);
    m_ctx->Draw(3, 0);

    // 2. Downsample chain (mip i-1 -> mip i)
    m_ctx->PSSetShader(m_psDownsample.Get(), nullptr, 0);
    for (uint32_t i = 1; i < kNumBloomMips; ++i) {
        m_ctx->PSSetShaderResources(0, 1, nullSrvs);
        m_ctx->OMSetRenderTargets(1, m_mips[i].rtv.GetAddressOf(), nullptr);
        setVP(m_mips[i].width, m_mips[i].height);
        UpdateCB(m_mips[i - 1].width, m_mips[i - 1].height, ov, 1.0f);
        ID3D11ShaderResourceView* src = m_mips[i - 1].srv.Get();
        m_ctx->PSSetShaderResources(0, 1, &src);
        m_ctx->Draw(3, 0);
    }

    // 3. Upsample chain (mip i+1 -> mip i with additive blend)
    m_ctx->OMSetBlendState(m_bsAdditive.Get(), blendFactor, 0xFFFFFFFFu);
    m_ctx->PSSetShader(m_psUpsample.Get(), nullptr, 0);
    for (int i = static_cast<int>(kNumBloomMips) - 2; i >= 0; --i) {
        m_ctx->PSSetShaderResources(0, 1, nullSrvs);
        m_ctx->OMSetRenderTargets(1, m_mips[i].rtv.GetAddressOf(), nullptr);
        setVP(m_mips[i].width, m_mips[i].height);
        UpdateCB(m_mips[i + 1].width, m_mips[i + 1].height, ov, 1.0f);
        ID3D11ShaderResourceView* src = m_mips[i + 1].srv.Get();
        m_ctx->PSSetShaderResources(0, 1, &src);
        m_ctx->Draw(3, 0);
    }

    // 4. Composite (HDR scene + bloom mip 0 -> SwapChain backbuffer)
    m_ctx->PSSetShaderResources(0, 2, nullSrvs);
    m_ctx->OMSetBlendState(m_bsOpaque.Get(), blendFactor, 0xFFFFFFFFu);
    m_ctx->OMSetRenderTargets(1, &backBufferRtv, nullptr);
    setVP(width, height);
    UpdateCB(width, height, ov, 1.0f);
    m_ctx->PSSetShader(m_psComposite.Get(), nullptr, 0);
    ID3D11ShaderResourceView* compSrvs[2] = {hdrSrv, m_mips[0].srv.Get()};
    m_ctx->PSSetShaderResources(0, 2, compSrvs);
    m_ctx->Draw(3, 0);

    m_ctx->PSSetShaderResources(0, 2, nullSrvs);
    m_ctx->OMSetRenderTargets(0, nullptr, nullptr);
}

} // namespace sw
