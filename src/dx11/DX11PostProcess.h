#pragma once

#include "../rhi/IRenderBackend.h"

#include <d3d11.h>
#include <wrl/client.h>
#include <array>
#include <cstdint>
#include <string>

namespace sw {

class DX11PostProcess {
public:
    bool Init(ID3D11Device* device, ID3D11DeviceContext* context, const std::string& shaderPath);
    bool Resize(uint32_t width, uint32_t height);
    void Shutdown();

    bool IsReady() const { return m_ready; }

    void Execute(ID3D11ShaderResourceView* hdrSrv,
                 ID3D11RenderTargetView* backBufferRtv,
                 uint32_t width,
                 uint32_t height,
                 const DebugOverrides& ov);

private:
    static constexpr uint32_t kNumBloomMips = 5;

    struct BloomMip {
        uint32_t width = 0;
        uint32_t height = 0;
        Microsoft::WRL::ComPtr<ID3D11Texture2D>          tex;
        Microsoft::WRL::ComPtr<ID3D11RenderTargetView>   rtv;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    };

    void UpdateCB(uint32_t srcW, uint32_t srcH, const DebugOverrides& ov, float filterRadius);

    ID3D11Device*        m_device = nullptr;
    ID3D11DeviceContext* m_ctx    = nullptr;
    bool m_ready = false;

    Microsoft::WRL::ComPtr<ID3D11VertexShader> m_vsFullscreen;
    Microsoft::WRL::ComPtr<ID3D11PixelShader>  m_psPrefilter;
    Microsoft::WRL::ComPtr<ID3D11PixelShader>  m_psDownsample;
    Microsoft::WRL::ComPtr<ID3D11PixelShader>  m_psUpsample;
    Microsoft::WRL::ComPtr<ID3D11PixelShader>  m_psComposite;
    Microsoft::WRL::ComPtr<ID3D11PixelShader>  m_psPassthrough;

    Microsoft::WRL::ComPtr<ID3D11Buffer>            m_cbPost;
    Microsoft::WRL::ComPtr<ID3D11SamplerState>      m_sampLinearClamp;
    Microsoft::WRL::ComPtr<ID3D11RasterizerState>   m_rsNoCull;
    Microsoft::WRL::ComPtr<ID3D11DepthStencilState> m_dssDisable;
    Microsoft::WRL::ComPtr<ID3D11BlendState>        m_bsOpaque;
    Microsoft::WRL::ComPtr<ID3D11BlendState>        m_bsAdditive;

    std::array<BloomMip, kNumBloomMips> m_mips{};
};

} // namespace sw
