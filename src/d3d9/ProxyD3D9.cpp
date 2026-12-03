#include "ProxyD3D9.h"
#include "ProxyDevice9.h"
#include "../dx11/DX11Backend.h"
#include "../dx12/DX12Backend.h"
#include "../dx12/DX12BridgeBackend.h"
#include "../config/Config.h"
#include "../config/Logger.h"
#include "../hooks/EngineHooks.h"

#include <algorithm>
#include <cstring>
#include <float.h>
#include <memory>

namespace sw {

ProxyD3D9::ProxyD3D9() {
    if (!DX11Backend::QueryAdapterModes(m_modes, m_adapterDesc)) {
        m_modes = {
            {1024, 768}, {1280, 720}, {1280, 1024},
            {1600, 900}, {1920, 1080}, {2560, 1440}, {3840, 2160}
        };
        m_adapterDesc = "Direct3D 11 Adapter";
    } else {
        std::vector<std::pair<uint32_t, uint32_t>> filtered;
        filtered.reserve(m_modes.size());
        for (const auto& m : m_modes) {
            if (m.first >= 1024 && m.second >= 720) {
                filtered.push_back(m);
            }
        }
        if (!filtered.empty()) {
            m_modes = std::move(filtered);
        }
        std::sort(m_modes.begin(), m_modes.end(), [](const auto& a, const auto& b) {
            return (a.first != b.first) ? (a.first < b.first) : (a.second < b.second);
        });
    }
    SW_LOG_INFO("ProxyD3D9 initialized (%zu display modes, adapter='%s')",
                m_modes.size(), m_adapterDesc.c_str());
}

void ProxyD3D9::FillDefaultCaps(D3DCAPS9* c) {
    if (!c) return;
    std::memset(c, 0, sizeof(*c));
    c->DeviceType = D3DDEVTYPE_HAL;
    c->AdapterOrdinal = 0;
    c->Caps = D3DCAPS_READ_SCANLINE;
    c->Caps2 = D3DCAPS2_FULLSCREENGAMMA | D3DCAPS2_DYNAMICTEXTURES | D3DCAPS2_CANAUTOGENMIPMAP;
    c->Caps3 = D3DCAPS3_ALPHA_FULLSCREEN_FLIP_OR_DISCARD;
    c->PresentationIntervals = D3DPRESENT_INTERVAL_DEFAULT | D3DPRESENT_INTERVAL_ONE | D3DPRESENT_INTERVAL_IMMEDIATE;
    c->CursorCaps = D3DCURSORCAPS_COLOR;
    c->DevCaps = D3DDEVCAPS_EXECUTESYSTEMMEMORY | D3DDEVCAPS_EXECUTEVIDEOMEMORY |
                 D3DDEVCAPS_TLVERTEXSYSTEMMEMORY | D3DDEVCAPS_TLVERTEXVIDEOMEMORY |
                 D3DDEVCAPS_TEXTURESYSTEMMEMORY | D3DDEVCAPS_TEXTUREVIDEOMEMORY |
                 D3DDEVCAPS_DRAWPRIMTLVERTEX | D3DDEVCAPS_HWTRANSFORMANDLIGHT |
                 D3DDEVCAPS_CANBLTSYSTONONLOCAL | D3DDEVCAPS_HWRASTERIZATION |
                 D3DDEVCAPS_PUREDEVICE | D3DDEVCAPS_DRAWPRIMITIVES2 | D3DDEVCAPS_DRAWPRIMITIVES2EX;

    c->PrimitiveMiscCaps = D3DPMISCCAPS_MASKZ | D3DPMISCCAPS_CULLNONE | D3DPMISCCAPS_CULLCW |
                           D3DPMISCCAPS_CULLCCW | D3DPMISCCAPS_COLORWRITEENABLE |
                           D3DPMISCCAPS_BLENDOP | D3DPMISCCAPS_TSSARGTEMP;
    c->RasterCaps = D3DPRASTERCAPS_DITHER | D3DPRASTERCAPS_ZTEST | D3DPRASTERCAPS_FOGVERTEX |
                    D3DPRASTERCAPS_FOGTABLE | D3DPRASTERCAPS_MIPMAPLODBIAS |
                    D3DPRASTERCAPS_ANISOTROPY | D3DPRASTERCAPS_WFOG | D3DPRASTERCAPS_ZFOG |
                    D3DPRASTERCAPS_SCISSORTEST;
    c->ZCmpCaps = 0xFF;
    c->SrcBlendCaps = 0x3FFF;
    c->DestBlendCaps = 0x3FFF;
    c->AlphaCmpCaps = 0xFF;
    c->ShadeCaps = D3DPSHADECAPS_COLORGOURAUDRGB | D3DPSHADECAPS_SPECULARGOURAUDRGB |
                   D3DPSHADECAPS_ALPHAGOURAUDBLEND | D3DPSHADECAPS_FOGGOURAUD;
    c->TextureCaps = D3DPTEXTURECAPS_PERSPECTIVE | D3DPTEXTURECAPS_ALPHA |
                     D3DPTEXTURECAPS_NONPOW2CONDITIONAL | D3DPTEXTURECAPS_MIPMAP |
                     D3DPTEXTURECAPS_PROJECTED | D3DPTEXTURECAPS_CUBEMAP;
    c->TextureFilterCaps = D3DPTFILTERCAPS_MINFPOINT | D3DPTFILTERCAPS_MINFLINEAR | D3DPTFILTERCAPS_MINFANISOTROPIC |
                           D3DPTFILTERCAPS_MIPFPOINT | D3DPTFILTERCAPS_MIPFLINEAR |
                           D3DPTFILTERCAPS_MAGFPOINT | D3DPTFILTERCAPS_MAGFLINEAR | D3DPTFILTERCAPS_MAGFANISOTROPIC;
    c->CubeTextureFilterCaps = c->TextureFilterCaps;
    c->TextureAddressCaps = D3DPTADDRESSCAPS_WRAP | D3DPTADDRESSCAPS_MIRROR |
                            D3DPTADDRESSCAPS_CLAMP | D3DPTADDRESSCAPS_BORDER |
                            D3DPTADDRESSCAPS_INDEPENDENTUV;
    c->MaxTextureWidth = 16384;
    c->MaxTextureHeight = 16384;
    c->MaxVolumeExtent = 2048;
    c->MaxTextureRepeat = 8192;
    c->MaxTextureAspectRatio = 8192;
    c->MaxAnisotropy = 16;
    c->MaxVertexW = 1e10f;
    c->GuardBandLeft = -1e8f;
    c->GuardBandTop = -1e8f;
    c->GuardBandRight = 1e8f;
    c->GuardBandBottom = 1e8f;
    c->MaxTextureBlendStages = 8;
    c->MaxSimultaneousTextures = 8;
    c->MaxActiveLights = 8;
    c->MaxUserClipPlanes = 6;
    c->MaxVertexBlendMatrices = 4;
    c->MaxVertexBlendMatrixIndex = 8;
    c->MaxPointSize = 64.0f;
    c->MaxPrimitiveCount = 0x00FFFFFF;
    c->MaxVertexIndex = 0x00FFFFFF;
    c->MaxStreams = 16;
    c->MaxStreamStride = 256;
    c->VertexShaderVersion = D3DVS_VERSION(3, 0);
    c->MaxVertexShaderConst = 256;
    c->PixelShaderVersion = D3DPS_VERSION(3, 0);
    c->PixelShader1xMaxValue = 8.0f;
    c->DevCaps2 = D3DDEVCAPS2_STREAMOFFSET;
    c->MaxVShaderInstructionsExecuted = 65535;
    c->MaxPShaderInstructionsExecuted = 65535;
}

HRESULT STDMETHODCALLTYPE ProxyD3D9::QueryInterface(REFIID riid, void** ppvObj) {
    if (!ppvObj) return E_POINTER;
    if (riid == __uuidof(IUnknown) || riid == __uuidof(IDirect3D9)) {
        AddRef();
        *ppvObj = this;
        return S_OK;
    }
    *ppvObj = nullptr;
    return E_NOINTERFACE;
}

ULONG STDMETHODCALLTYPE ProxyD3D9::AddRef() { return ++m_refCount; }

ULONG STDMETHODCALLTYPE ProxyD3D9::Release() {
    ULONG r = --m_refCount;
    if (r == 0) delete this;
    return r;
}

HRESULT STDMETHODCALLTYPE ProxyD3D9::RegisterSoftwareDevice(void*) { return D3D_OK; }
UINT    STDMETHODCALLTYPE ProxyD3D9::GetAdapterCount() { return 1; }

HRESULT STDMETHODCALLTYPE ProxyD3D9::GetAdapterIdentifier(UINT Adapter, DWORD, D3DADAPTER_IDENTIFIER9* pIdentifier) {
    if (Adapter != 0 || !pIdentifier) return D3DERR_INVALIDCALL;
    std::memset(pIdentifier, 0, sizeof(*pIdentifier));
    strncpy(pIdentifier->Driver, "sw_dx11.dll", MAX_DEVICE_IDENTIFIER_STRING - 1);
    snprintf(pIdentifier->Description, MAX_DEVICE_IDENTIFIER_STRING - 1,
             "StarWolves DX11 (%s)", m_adapterDesc.c_str());
    strncpy(pIdentifier->DeviceName, "\\\\.\\DISPLAY1", 31);
    pIdentifier->VendorId = 0x10DE;
    pIdentifier->DeviceId = 0x1000;
    return D3D_OK;
}

UINT STDMETHODCALLTYPE ProxyD3D9::GetAdapterModeCount(UINT Adapter, D3DFORMAT Format) {
    if (Adapter != 0) return 0;
    if (Format == D3DFMT_X8R8G8B8) {
        return static_cast<UINT>(m_modes.size());
    }
    return 0;
}

HRESULT STDMETHODCALLTYPE ProxyD3D9::EnumAdapterModes(UINT Adapter, D3DFORMAT Format, UINT Mode, D3DDISPLAYMODE* pMode) {
    if (Adapter != 0 || !pMode || Mode >= m_modes.size()) return D3DERR_INVALIDCALL;
    if (Format != D3DFMT_X8R8G8B8) {
        return D3DERR_NOTAVAILABLE;
    }
    pMode->Width = m_modes[Mode].first;
    pMode->Height = m_modes[Mode].second;
    pMode->RefreshRate = 60;
    pMode->Format = Format;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyD3D9::GetAdapterDisplayMode(UINT Adapter, D3DDISPLAYMODE* pMode) {
    if (Adapter != 0 || !pMode) return D3DERR_INVALIDCALL;
    pMode->Width = static_cast<UINT>(GetSystemMetrics(SM_CXSCREEN));
    pMode->Height = static_cast<UINT>(GetSystemMetrics(SM_CYSCREEN));
    pMode->RefreshRate = 60;
    pMode->Format = D3DFMT_X8R8G8B8;
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyD3D9::CheckDeviceType(UINT Adapter, D3DDEVTYPE, D3DFORMAT AdapterFormat, D3DFORMAT BackBufferFormat, BOOL) {
    if (Adapter != 0) return D3DERR_INVALIDCALL;
    if (AdapterFormat == D3DFMT_X8R8G8B8 || AdapterFormat == D3DFMT_R5G6B5) {
        if (BackBufferFormat == D3DFMT_X8R8G8B8 || BackBufferFormat == D3DFMT_A8R8G8B8 || BackBufferFormat == D3DFMT_R5G6B5) {
            return D3D_OK;
        }
    }
    return D3DERR_NOTAVAILABLE;
}

HRESULT STDMETHODCALLTYPE ProxyD3D9::CheckDeviceFormat(UINT Adapter, D3DDEVTYPE, D3DFORMAT, DWORD Usage, D3DRESOURCETYPE RType, D3DFORMAT CheckFormat) {
    if (Adapter != 0) return D3DERR_INVALIDCALL;
    if (RType == D3DRTYPE_SURFACE && (Usage & D3DUSAGE_DEPTHSTENCIL)) {
        if (CheckFormat == D3DFMT_D24S8 || CheckFormat == D3DFMT_D24X8 ||
            CheckFormat == D3DFMT_D32 || CheckFormat == D3DFMT_D16) {
            return D3D_OK;
        }
        return D3DERR_NOTAVAILABLE;
    }
    switch (CheckFormat) {
    case D3DFMT_A8R8G8B8:
    case D3DFMT_X8R8G8B8:
    case D3DFMT_R8G8B8:
    case D3DFMT_R5G6B5:
    case D3DFMT_X1R5G5B5:
    case D3DFMT_A1R5G5B5:
    case D3DFMT_A4R4G4B4:
    case D3DFMT_L8:
    case D3DFMT_A8L8:
    case D3DFMT_A8:
    case D3DFMT_DXT1:
    case D3DFMT_DXT2:
    case D3DFMT_DXT3:
    case D3DFMT_DXT4:
    case D3DFMT_DXT5:
        return D3D_OK;
    default:
        return D3DERR_NOTAVAILABLE;
    }
}

HRESULT STDMETHODCALLTYPE ProxyD3D9::CheckDeviceMultiSampleType(UINT Adapter, D3DDEVTYPE, D3DFORMAT, BOOL, D3DMULTISAMPLE_TYPE MultiSampleType, DWORD* pQualityLevels) {
    if (Adapter != 0) return D3DERR_INVALIDCALL;
    if (MultiSampleType == D3DMULTISAMPLE_NONE) {
        if (pQualityLevels) *pQualityLevels = 1;
        return D3D_OK;
    }
    return D3DERR_NOTAVAILABLE;
}

HRESULT STDMETHODCALLTYPE ProxyD3D9::CheckDepthStencilMatch(UINT Adapter, D3DDEVTYPE, D3DFORMAT, D3DFORMAT, D3DFORMAT DepthStencilFormat) {
    if (Adapter != 0) return D3DERR_INVALIDCALL;
    if (DepthStencilFormat == D3DFMT_D24S8 || DepthStencilFormat == D3DFMT_D24X8 ||
        DepthStencilFormat == D3DFMT_D32 || DepthStencilFormat == D3DFMT_D16) {
        return D3D_OK;
    }
    return D3DERR_NOTAVAILABLE;
}

HRESULT STDMETHODCALLTYPE ProxyD3D9::CheckDeviceFormatConversion(UINT, D3DDEVTYPE, D3DFORMAT, D3DFORMAT) {
    return D3D_OK;
}

HRESULT STDMETHODCALLTYPE ProxyD3D9::GetDeviceCaps(UINT Adapter, D3DDEVTYPE, D3DCAPS9* pCaps) {
    if (Adapter != 0 || !pCaps) return D3DERR_INVALIDCALL;
    FillDefaultCaps(pCaps);
    return D3D_OK;
}

HMONITOR STDMETHODCALLTYPE ProxyD3D9::GetAdapterMonitor(UINT) {
    POINT pt{0, 0};
    return MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
}

HRESULT STDMETHODCALLTYPE ProxyD3D9::CreateDevice(
    UINT, D3DDEVTYPE, HWND hFocusWindow, DWORD BehaviorFlags,
    D3DPRESENT_PARAMETERS* pPP, IDirect3DDevice9** ppReturnedDeviceInterface) {
    if (!ppReturnedDeviceInterface || !pPP) return D3DERR_INVALIDCALL;

    const unsigned int origFpuCw = _control87(0, 0);

    HWND hwnd = pPP->hDeviceWindow ? pPP->hDeviceWindow : hFocusWindow;
    uint32_t physW = 0, physH = 0;
    uint32_t virtW = 0, virtH = 0;
    bool useBorderless = false;
    Config::ComputeResolutions(hwnd,
                               pPP->BackBufferWidth,
                               pPP->BackBufferHeight,
                               pPP->Windowed != FALSE,
                               physW, physH,
                               virtW, virtH,
                               useBorderless);

    pPP->BackBufferWidth  = virtW;
    pPP->BackBufferHeight = virtH;
    pPP->Windowed = useBorderless ? FALSE : TRUE;
    EngineHooks::SetActiveDisplayState(physW, physH, useBorderless);

    SW_LOG_INFO("IDirect3D9::CreateDevice hwnd=%p backend=%s render=%ux%u virtual=%ux%u borderless=%d fmt=%u flags=0x%08X",
                hwnd, Config::Get().backend.c_str(), physW, physH, virtW, virtH, useBorderless ? 1 : 0,
                static_cast<uint32_t>(pPP->BackBufferFormat), BehaviorFlags);

    std::unique_ptr<IRenderBackend> backend;
    const std::string& desiredBackend = Config::Get().backend;
    if (desiredBackend == "DX12_64") {
        auto bridge = std::make_unique<DX12BridgeBackend>();
        if (bridge->Init(hwnd, physW, physH, virtW, virtH, !useBorderless)) {
            backend = std::move(bridge);
        } else {
            SW_LOG_ERROR("DX12BridgeBackend::Init failed; falling back to 32-bit DX12Backend");
            bridge->Shutdown();
        }
    }
    if (!backend && (desiredBackend == "DX12_64" || desiredBackend == "DX12")) {
        auto dx12 = std::make_unique<DX12Backend>();
        if (dx12->Init(hwnd, physW, physH, virtW, virtH, !useBorderless)) {
            backend = std::move(dx12);
        } else {
            SW_LOG_ERROR("DX12Backend::Init failed; falling back to DX11Backend");
            dx12->Shutdown();
        }
    }
    if (!backend) {
        auto dx11 = std::make_unique<DX11Backend>();
        if (!dx11->Init(hwnd, physW, physH, virtW, virtH, !useBorderless)) {
            SW_LOG_ERROR("DX11Backend::Init failed during CreateDevice");
            return D3DERR_NOTAVAILABLE;
        }
        backend = std::move(dx11);
    }

    const unsigned int postBackendCw = _control87(0, 0);
    SW_LOG_INFO("x87 FPU CW before backend=0x%08X after backend=0x%08X", origFpuCw, postBackendCw);

    auto* dev = new ProxyDevice9(this, std::move(backend), hwnd, BehaviorFlags, origFpuCw, *pPP);
    *ppReturnedDeviceInterface = dev;
    return D3D_OK;
}

} // namespace sw
