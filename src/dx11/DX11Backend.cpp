#include "DX11Backend.h"
#include "../config/Config.h"
#include "../config/Logger.h"

#include <imgui.h>
#include <imgui_impl_dx11.h>
#include <Windows.h>
#include <algorithm>
#include <cstring>

namespace sw {

namespace {

HMODULE LoadSystemDLL(const char* dllName) {
    char sysDir[MAX_PATH] = {};
    GetSystemDirectoryA(sysDir, MAX_PATH);
    std::string fullPath = std::string(sysDir) + "\\" + dllName;
    HMODULE mod = LoadLibraryA(fullPath.c_str());
    if (!mod) {
        mod = LoadLibraryA(dllName);
    }
    return mod;
}

uint32_t PrimCountToVertexCount(PrimitiveType prim, uint32_t primCount) {
    switch (prim) {
    case PrimitiveType::PointList:     return primCount;
    case PrimitiveType::LineList:      return primCount * 2;
    case PrimitiveType::LineStrip:     return primCount + 1;
    case PrimitiveType::TriangleList:  return primCount * 3;
    case PrimitiveType::TriangleStrip: return primCount + 2;
    case PrimitiveType::TriangleFan:   return primCount + 2;
    }
    return 0;
}

D3D11_PRIMITIVE_TOPOLOGY ToD3D11Topology(PrimitiveType prim) {
    switch (prim) {
    case PrimitiveType::PointList:     return D3D11_PRIMITIVE_TOPOLOGY_POINTLIST;
    case PrimitiveType::LineList:      return D3D11_PRIMITIVE_TOPOLOGY_LINELIST;
    case PrimitiveType::LineStrip:     return D3D11_PRIMITIVE_TOPOLOGY_LINESTRIP;
    case PrimitiveType::TriangleList:  return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    case PrimitiveType::TriangleStrip: return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    case PrimitiveType::TriangleFan:   return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST; // expanded via IB
    }
    return D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
}

DXGI_FORMAT ToDXGIFormat(RHIFormat fmt) {
    switch (fmt) {
    case RHIFormat::BC1_UNorm: return DXGI_FORMAT_BC1_UNORM;
    case RHIFormat::BC2_UNorm: return DXGI_FORMAT_BC2_UNORM;
    case RHIFormat::BC3_UNorm: return DXGI_FORMAT_BC3_UNORM;
    case RHIFormat::BC7_UNorm: return DXGI_FORMAT_BC7_UNORM;
    default:                   return DXGI_FORMAT_B8G8R8A8_UNORM;
    }
}

bool IsCompressedFormat(RHIFormat fmt) {
    return fmt == RHIFormat::BC1_UNorm || fmt == RHIFormat::BC2_UNorm ||
           fmt == RHIFormat::BC3_UNorm || fmt == RHIFormat::BC7_UNorm;
}

void ConvertMipToBGRA8(RHIFormat fmt, uint32_t w, uint32_t h, const uint8_t* src, uint32_t srcPitch, std::vector<uint8_t>& dst) {
    dst.resize(static_cast<size_t>(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* row = src + static_cast<size_t>(y) * srcPitch;
        uint8_t* out = dst.data() + static_cast<size_t>(y) * w * 4;
        switch (fmt) {
        case RHIFormat::B8G8R8X8_UNorm:
            for (uint32_t x = 0; x < w; ++x) {
                out[x * 4 + 0] = row[x * 4 + 0];
                out[x * 4 + 1] = row[x * 4 + 1];
                out[x * 4 + 2] = row[x * 4 + 2];
                out[x * 4 + 3] = 0xFF;
            }
            break;
        case RHIFormat::R8G8B8_Expand:
            for (uint32_t x = 0; x < w; ++x) {
                out[x * 4 + 0] = row[x * 3 + 0];
                out[x * 4 + 1] = row[x * 3 + 1];
                out[x * 4 + 2] = row[x * 3 + 2];
                out[x * 4 + 3] = 0xFF;
            }
            break;
        case RHIFormat::R5G6B5_Expand: {
            const auto* s16 = reinterpret_cast<const uint16_t*>(row);
            for (uint32_t x = 0; x < w; ++x) {
                uint16_t v = s16[x];
                uint8_t r = static_cast<uint8_t>(((v >> 11) & 0x1F) * 255 / 31);
                uint8_t g = static_cast<uint8_t>(((v >> 5)  & 0x3F) * 255 / 63);
                uint8_t b = static_cast<uint8_t>((v & 0x1F) * 255 / 31);
                out[x * 4 + 0] = b; out[x * 4 + 1] = g; out[x * 4 + 2] = r; out[x * 4 + 3] = 0xFF;
            }
            break;
        }
        case RHIFormat::A1R5G5B5_Expand: {
            const auto* s16 = reinterpret_cast<const uint16_t*>(row);
            for (uint32_t x = 0; x < w; ++x) {
                uint16_t v = s16[x];
                uint8_t a = (v & 0x8000) ? 0xFF : 0x00;
                uint8_t r = static_cast<uint8_t>(((v >> 10) & 0x1F) * 255 / 31);
                uint8_t g = static_cast<uint8_t>(((v >> 5)  & 0x1F) * 255 / 31);
                uint8_t b = static_cast<uint8_t>((v & 0x1F) * 255 / 31);
                out[x * 4 + 0] = b; out[x * 4 + 1] = g; out[x * 4 + 2] = r; out[x * 4 + 3] = a;
            }
            break;
        }
        case RHIFormat::A4R4G4B4_Expand: {
            const auto* s16 = reinterpret_cast<const uint16_t*>(row);
            for (uint32_t x = 0; x < w; ++x) {
                uint16_t v = s16[x];
                uint8_t a = static_cast<uint8_t>(((v >> 12) & 0xF) * 17);
                uint8_t r = static_cast<uint8_t>(((v >> 8)  & 0xF) * 17);
                uint8_t g = static_cast<uint8_t>(((v >> 4)  & 0xF) * 17);
                uint8_t b = static_cast<uint8_t>((v & 0xF) * 17);
                out[x * 4 + 0] = b; out[x * 4 + 1] = g; out[x * 4 + 2] = r; out[x * 4 + 3] = a;
            }
            break;
        }
        case RHIFormat::L8_Expand:
            for (uint32_t x = 0; x < w; ++x) {
                uint8_t l = row[x];
                out[x * 4 + 0] = l; out[x * 4 + 1] = l; out[x * 4 + 2] = l; out[x * 4 + 3] = 0xFF;
            }
            break;
        case RHIFormat::A8L8_Expand:
            for (uint32_t x = 0; x < w; ++x) {
                uint8_t l = row[x * 2 + 0];
                uint8_t a = row[x * 2 + 1];
                out[x * 4 + 0] = l; out[x * 4 + 1] = l; out[x * 4 + 2] = l; out[x * 4 + 3] = a;
            }
            break;
        case RHIFormat::A8_Expand:
            for (uint32_t x = 0; x < w; ++x) {
                out[x * 4 + 0] = 0xFF; out[x * 4 + 1] = 0xFF; out[x * 4 + 2] = 0xFF; out[x * 4 + 3] = row[x];
            }
            break;
        default:
            std::memcpy(out, row, static_cast<size_t>(w) * 4);
            break;
        }
    }
}

} // namespace

DX11Backend::~DX11Backend() {
    Shutdown();
}

bool DX11Backend::QueryAdapterModes(std::vector<std::pair<uint32_t, uint32_t>>& outModes, std::string& outAdapterDesc) {
    outModes.clear();
    HMODULE dxgi = LoadSystemDLL("dxgi.dll");
    if (!dxgi) {
        return false;
    }
    using PFN_CreateDXGIFactory1 = HRESULT(WINAPI*)(REFIID, void**);
    auto fnCreateFactory = reinterpret_cast<PFN_CreateDXGIFactory1>(GetProcAddress(dxgi, "CreateDXGIFactory1"));
    if (!fnCreateFactory) {
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(fnCreateFactory(__uuidof(IDXGIFactory1), reinterpret_cast<void**>(factory.GetAddressOf())))) {
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    if (SUCCEEDED(factory->EnumAdapters1(0, &adapter))) {
        DXGI_ADAPTER_DESC1 ad{};
        if (SUCCEEDED(adapter->GetDesc1(&ad))) {
            char descBuf[128] = {};
            WideCharToMultiByte(CP_ACP, 0, ad.Description, -1, descBuf, sizeof(descBuf), nullptr, nullptr);
            outAdapterDesc = descBuf;
        }
        Microsoft::WRL::ComPtr<IDXGIOutput> output;
        if (SUCCEEDED(adapter->EnumOutputs(0, &output))) {
            UINT numModes = 0;
            output->GetDisplayModeList(DXGI_FORMAT_B8G8R8A8_UNORM, 0, &numModes, nullptr);
            if (numModes > 0) {
                std::vector<DXGI_MODE_DESC> list(numModes);
                if (SUCCEEDED(output->GetDisplayModeList(DXGI_FORMAT_B8G8R8A8_UNORM, 0, &numModes, list.data()))) {
                    for (const auto& m : list) {
                        std::pair<uint32_t, uint32_t> wh(m.Width, m.Height);
                        if (std::find(outModes.begin(), outModes.end(), wh) == outModes.end()) {
                            outModes.push_back(wh);
                        }
                    }
                }
            }
        }
    }
    return !outModes.empty();
}

void DX11Backend::ApplyWindowMode(HWND hwnd, uint32_t width, uint32_t height, bool windowed, bool preservePos) {
    if (!hwnd) return;
    if (!windowed) {
        HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoA(mon, &mi);
        const int monX = mi.rcMonitor.left;
        const int monY = mi.rcMonitor.top;
        const int monW = mi.rcMonitor.right - mi.rcMonitor.left;
        const int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;

        LONG style = GetWindowLongA(hwnd, GWL_STYLE);
        style &= ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_BORDER | WS_DLGFRAME);
        style |= WS_POPUP | WS_VISIBLE;
        SetWindowLongA(hwnd, GWL_STYLE, style);

        LONG exStyle = GetWindowLongA(hwnd, GWL_EXSTYLE);
        exStyle &= ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME);
        SetWindowLongA(hwnd, GWL_EXSTYLE, exStyle);

        SetWindowPos(hwnd, HWND_TOP, monX, monY, monW, monH,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
        SW_LOG_INFO("Applied Borderless Fullscreen window at (%d,%d) %dx%d (render=%ux%u)",
                    monX, monY, monW, monH, width, height);
        return;
    }

    RECT rc{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    LONG style = GetWindowLongA(hwnd, GWL_STYLE);
    style &= ~WS_POPUP;
    style |= WS_OVERLAPPEDWINDOW | WS_VISIBLE;
    SetWindowLongA(hwnd, GWL_STYLE, style);

    AdjustWindowRect(&rc, style, FALSE);
    const int winW = rc.right - rc.left;
    const int winH = rc.bottom - rc.top;

    if (preservePos) {
        SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, winW, winH,
                     SWP_NOMOVE | SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
        SW_LOG_INFO("Preserved Windowed position on resize window=%dx%d (render=%ux%u)",
                    winW, winH, width, height);
        return;
    }

    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    int posX = 0;
    int posY = 0;
    if (GetMonitorInfoA(mon, &mi)) {
        const int workW = mi.rcWork.right - mi.rcWork.left;
        const int workH = mi.rcWork.bottom - mi.rcWork.top;
        posX = mi.rcWork.left + std::max(0, (workW - winW) / 2);
        posY = mi.rcWork.top + std::max(0, (workH - winH) / 2);
    }

    SetWindowPos(hwnd, HWND_NOTOPMOST, posX, posY, winW, winH,
                 SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    SW_LOG_INFO("Applied Windowed mode at (%d,%d) window=%dx%d (render=%ux%u)",
                posX, posY, winW, winH, width, height);
}

bool DX11Backend::Init(HWND hwnd, uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight, bool windowed) {
    m_hwnd = hwnd;
    m_width = width > 0 ? width : 1280;
    m_height = height > 0 ? height : 720;
    m_virtualWidth = virtualWidth > 0 ? virtualWidth : m_width;
    m_virtualHeight = virtualHeight > 0 ? virtualHeight : m_height;
    m_windowed = windowed;
    m_stats.virtualWidth = m_virtualWidth;
    m_stats.virtualHeight = m_virtualHeight;
    m_stats.borderless = !windowed;

    const auto& cfg = Config::Get();
    m_overrides.vsync = cfg.vsync;
    m_overrides.forceAnisotropy = cfg.forceAnisotropy;
    m_overrides.msaaSamples = cfg.msaaSamples;
    m_requestedMsaaSamples = cfg.msaaSamples;
    m_overrides.hdrBloomEnabled = cfg.hdrBloomEnabled;
    m_overrides.toneMapMode = cfg.toneMapMode;
    m_overrides.bloomIntensity = cfg.bloomIntensity;
    m_overrides.bloomThreshold = cfg.bloomThreshold;
    m_overrides.bloomKnee = cfg.bloomKnee;
    m_overrides.additiveHdrBoost = cfg.additiveHdrBoost;
    m_overrides.exposure = cfg.exposure;
    m_overrides.perPixelLighting = cfg.perPixelLighting;
    m_overrides.specularStrength = cfg.specularStrength;
    m_overrides.specularPower = cfg.specularPower;
    m_overrides.rimStrength = cfg.rimStrength;
    m_overrides.rimPower = cfg.rimPower;
    m_overrides.microBumpStrength = cfg.microBumpStrength;

    m_dxgiMod = LoadSystemDLL("dxgi.dll");
    m_d3d11Mod = LoadSystemDLL("d3d11.dll");
    if (!m_dxgiMod || !m_d3d11Mod) {
        SW_LOG_ERROR("Failed to load system d3d11.dll or dxgi.dll");
        return false;
    }

    using PFN_CreateDXGIFactory1 = HRESULT(WINAPI*)(REFIID, void**);
    auto fnCreateFactory = reinterpret_cast<PFN_CreateDXGIFactory1>(GetProcAddress(m_dxgiMod, "CreateDXGIFactory1"));
    auto fnCreateDevice  = reinterpret_cast<PFN_D3D11_CREATE_DEVICE>(GetProcAddress(m_d3d11Mod, "D3D11CreateDevice"));
    if (!fnCreateFactory || !fnCreateDevice) {
        SW_LOG_ERROR("Missing D3D11/DXGI entry points");
        return false;
    }

    HRESULT hr = fnCreateFactory(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(m_factory.GetAddressOf()));
    if (FAILED(hr)) {
        SW_LOG_ERROR("CreateDXGIFactory1(IDXGIFactory2) failed (0x%08X)", hr);
        return false;
    }

    UINT devFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
#if defined(_DEBUG)
    devFlags |= D3D11_CREATE_DEVICE_DEBUG;
#endif
    const D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    D3D_FEATURE_LEVEL chosenLevel{};
    hr = fnCreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, devFlags,
                        levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                        &m_device, &chosenLevel, &m_context);
    if (FAILED(hr)) {
        // Retry without debug layer if SDK debug layer isn't installed
        devFlags &= ~D3D11_CREATE_DEVICE_DEBUG;
        hr = fnCreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, devFlags,
                            levels, static_cast<UINT>(std::size(levels)), D3D11_SDK_VERSION,
                            &m_device, &chosenLevel, &m_context);
        if (FAILED(hr)) {
            SW_LOG_ERROR("D3D11CreateDevice failed (0x%08X)", hr);
            return false;
        }
    }

    // Check tearing support for Flip Model VSync off
    Microsoft::WRL::ComPtr<IDXGIFactory5> factory5;
    if (SUCCEEDED(m_factory.As(&factory5))) {
        BOOL tearing = FALSE;
        if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing)))) {
            m_allowTearing = (tearing == TRUE);
        }
    }

    ApplyWindowMode(m_hwnd, m_width, m_height, m_windowed);

    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.Width = m_width;
    scd.Height = m_height;
    scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.SampleDesc.Count = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = 2;
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.Scaling = DXGI_SCALING_STRETCH;
    scd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    scd.Flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

    hr = m_factory->CreateSwapChainForHwnd(m_device.Get(), m_hwnd, &scd, nullptr, nullptr, &m_swapChain);
    if (FAILED(hr)) {
        SW_LOG_ERROR("CreateSwapChainForHwnd failed (0x%08X)", hr);
        return false;
    }

    // Disable DXGI Alt+Enter exclusive fullscreen takeover when using Borderless
    m_factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER);

    const std::string resolvedShader = cfg.ResolvePath(cfg.shaderPath);
    if (!m_pipeline.Init(m_device.Get(), m_context.Get(), resolvedShader)) {
        return false;
    }

    const std::string resolvedPostShader = cfg.ResolvePath(cfg.postShaderPath);
    if (!m_postProcess.Init(m_device.Get(), m_context.Get(), resolvedPostShader)) {
        SW_LOG_ERROR("DX11PostProcess init failed; continuing without HDR/Bloom");
    }

    if (!CreateSwapChainResources(m_width, m_height)) {
        return false;
    }

    m_lastFrameTime = std::chrono::steady_clock::now();
    const float uiScale = static_cast<float>(m_height) / static_cast<float>(std::max(1u, m_virtualHeight));
    SW_LOG_INFO("DX11Backend ready (render=%ux%u, virtual=%ux%u, scale=%.2fx, msaa=%ux, tearing=%d, borderless=%d)",
                m_width, m_height, m_virtualWidth, m_virtualHeight, uiScale, m_msaaSamples,
                m_allowTearing ? 1 : 0, !m_windowed ? 1 : 0);
    return true;
}

ID3D11RenderTargetView* DX11Backend::GetSceneRTV() const {
    if (m_postProcess.IsReady()) {
        if (m_msaaSamples > 1 && m_hdrMsaaRtv) {
            return m_hdrMsaaRtv.Get();
        }
        if (m_hdrRtv) {
            return m_hdrRtv.Get();
        }
    }
    return m_rtv.Get();
}

uint32_t DX11Backend::ResolveSupportedMSAA(uint32_t requested) const {
    if (!m_device || !m_postProcess.IsReady() || requested <= 1) {
        return 1;
    }
    static constexpr uint32_t kCandidates[] = { 8, 4, 2 };
    for (uint32_t s : kCandidates) {
        if (s > requested) continue;
        UINT hdrQ = 0;
        UINT dsvQ = 0;
        if (SUCCEEDED(m_device->CheckMultisampleQualityLevels(DXGI_FORMAT_R16G16B16A16_FLOAT, s, &hdrQ)) && hdrQ > 0 &&
            SUCCEEDED(m_device->CheckMultisampleQualityLevels(DXGI_FORMAT_D24_UNORM_S8_UINT, s, &dsvQ)) && dsvQ > 0) {
            return s;
        }
    }
    return 1;
}

bool DX11Backend::RecreateSceneTargets(uint32_t width, uint32_t height) {
    if (!m_device || !m_context || width == 0 || height == 0) {
        return false;
    }

    m_context->OMSetRenderTargets(0, nullptr, nullptr);
    m_hdrMsaaRtv.Reset();
    m_hdrMsaaTex.Reset();
    m_hdrSrv.Reset();
    m_hdrRtv.Reset();
    m_hdrTex.Reset();
    m_dsv.Reset();
    m_depthTex.Reset();

    m_requestedMsaaSamples = m_overrides.msaaSamples;
    m_msaaSamples = ResolveSupportedMSAA(m_requestedMsaaSamples);

    D3D11_TEXTURE2D_DESC hd{};
    hd.Width = width;
    hd.Height = height;
    hd.MipLevels = 1;
    hd.ArraySize = 1;
    hd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
    hd.SampleDesc.Count = 1;
    hd.Usage = D3D11_USAGE_DEFAULT;
    hd.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
    if (FAILED(m_device->CreateTexture2D(&hd, nullptr, &m_hdrTex)) ||
        FAILED(m_device->CreateRenderTargetView(m_hdrTex.Get(), nullptr, &m_hdrRtv)) ||
        FAILED(m_device->CreateShaderResourceView(m_hdrTex.Get(), nullptr, &m_hdrSrv))) {
        SW_LOG_ERROR("Failed to create RGBA16F HDR render target (%ux%u)", width, height);
        return false;
    }

    if (m_msaaSamples > 1) {
        D3D11_TEXTURE2D_DESC msd{};
        msd.Width = width;
        msd.Height = height;
        msd.MipLevels = 1;
        msd.ArraySize = 1;
        msd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        msd.SampleDesc.Count = m_msaaSamples;
        msd.SampleDesc.Quality = 0;
        msd.Usage = D3D11_USAGE_DEFAULT;
        msd.BindFlags = D3D11_BIND_RENDER_TARGET;
        if (FAILED(m_device->CreateTexture2D(&msd, nullptr, &m_hdrMsaaTex)) ||
            FAILED(m_device->CreateRenderTargetView(m_hdrMsaaTex.Get(), nullptr, &m_hdrMsaaRtv))) {
            SW_LOG_ERROR("Failed to create %ux MSAA RGBA16F target (%ux%u); falling back to 1x",
                         m_msaaSamples, width, height);
            m_hdrMsaaRtv.Reset();
            m_hdrMsaaTex.Reset();
            m_msaaSamples = 1;
        }
    }

    D3D11_TEXTURE2D_DESC dd{};
    dd.Width = width;
    dd.Height = height;
    dd.MipLevels = 1;
    dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
    dd.SampleDesc.Count = m_msaaSamples;
    dd.SampleDesc.Quality = 0;
    dd.Usage = D3D11_USAGE_DEFAULT;
    dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    HRESULT hr = m_device->CreateTexture2D(&dd, nullptr, &m_depthTex);
    if (FAILED(hr)) {
        SW_LOG_ERROR("CreateTexture2D depth failed (msaa=%ux, hr=0x%08X)", m_msaaSamples, hr);
        return false;
    }

    hr = m_device->CreateDepthStencilView(m_depthTex.Get(), nullptr, &m_dsv);
    if (FAILED(hr)) {
        SW_LOG_ERROR("CreateDepthStencilView failed (msaa=%ux, hr=0x%08X)", m_msaaSamples, hr);
        return false;
    }

    ID3D11RenderTargetView* sceneRtv = GetSceneRTV();
    m_context->OMSetRenderTargets(1, &sceneRtv, m_dsv.Get());
    m_stats.msaaSamples = m_msaaSamples;
    SW_LOG_INFO("Scene targets created (%ux%u, HDR=RGBA16F, MSAA=%ux)", width, height, m_msaaSamples);
    return true;
}

bool DX11Backend::CreateSwapChainResources(uint32_t width, uint32_t height) {
    m_rtv.Reset();

    Microsoft::WRL::ComPtr<ID3D11Texture2D> backBuffer;
    HRESULT hr = m_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(backBuffer.GetAddressOf()));
    if (FAILED(hr)) {
        SW_LOG_ERROR("SwapChain GetBuffer failed (0x%08X)", hr);
        return false;
    }

    hr = m_device->CreateRenderTargetView(backBuffer.Get(), nullptr, &m_rtv);
    if (FAILED(hr)) {
        SW_LOG_ERROR("CreateRenderTargetView failed (0x%08X)", hr);
        return false;
    }

    if (!RecreateSceneTargets(width, height)) {
        return false;
    }
    if (!m_postProcess.Resize(width, height)) {
        SW_LOG_ERROR("DX11PostProcess::Resize(%ux%u) failed", width, height);
    }

    m_stats.width = width;
    m_stats.height = height;
    return true;
}

bool DX11Backend::Resize(uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight, bool windowed) {
    if (!m_swapChain || width == 0 || height == 0) {
        return false;
    }
    const bool wasWindowed = m_windowed;
    m_width = width;
    m_height = height;
    m_virtualWidth = virtualWidth > 0 ? virtualWidth : m_width;
    m_virtualHeight = virtualHeight > 0 ? virtualHeight : m_height;
    m_windowed = windowed;
    m_stats.virtualWidth = m_virtualWidth;
    m_stats.virtualHeight = m_virtualHeight;
    m_stats.borderless = !windowed;

    m_context->OMSetRenderTargets(0, nullptr, nullptr);
    m_rtv.Reset();
    m_hdrMsaaRtv.Reset();
    m_hdrMsaaTex.Reset();
    m_hdrSrv.Reset();
    m_hdrRtv.Reset();
    m_hdrTex.Reset();
    m_dsv.Reset();
    m_depthTex.Reset();

    ApplyWindowMode(m_hwnd, width, height, windowed, wasWindowed && windowed);

    UINT flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    HRESULT hr = m_swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, flags);
    if (FAILED(hr)) {
        SW_LOG_ERROR("SwapChain ResizeBuffers failed (0x%08X)", hr);
        return false;
    }
    return CreateSwapChainResources(width, height);
}

void DX11Backend::Shutdown() {
    if (m_context) {
        m_context->ClearState();
    }
    m_postProcess.Shutdown();
    m_pipeline.Shutdown();
    m_buffers.clear();
    {
        std::lock_guard<std::mutex> lock(m_texMutex);
        m_textures.clear();
    }
    m_dsv.Reset();
    m_depthTex.Reset();
    m_hdrMsaaRtv.Reset();
    m_hdrMsaaTex.Reset();
    m_hdrSrv.Reset();
    m_hdrRtv.Reset();
    m_hdrTex.Reset();
    m_rtv.Reset();
    m_swapChain.Reset();
    m_context.Reset();
    m_device.Reset();
    m_factory.Reset();
}

BufferHandle DX11Backend::CreateBuffer(const BufferDesc& desc, const void* initialData) {
    if (!m_device || desc.sizeBytes == 0) {
        return 0;
    }
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = desc.sizeBytes;
    bd.Usage = desc.isDynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT;
    bd.BindFlags = desc.isIndex ? D3D11_BIND_INDEX_BUFFER : D3D11_BIND_VERTEX_BUFFER;
    bd.CPUAccessFlags = desc.isDynamic ? D3D11_CPU_ACCESS_WRITE : 0;

    D3D11_SUBRESOURCE_DATA init{initialData, 0, 0};
    Microsoft::WRL::ComPtr<ID3D11Buffer> buf;
    HRESULT hr = m_device->CreateBuffer(&bd, initialData ? &init : nullptr, &buf);
    if (FAILED(hr)) {
        SW_LOG_ERROR("CreateBuffer failed (size=%u, hr=0x%08X)", desc.sizeBytes, hr);
        return 0;
    }

    BufferHandle h = m_nextHandle++;
    m_buffers.emplace(h, GPUBuffer{desc, std::move(buf)});
    return h;
}

void DX11Backend::UpdateBuffer(BufferHandle handle, uint32_t offset, uint32_t size, const void* data) {
    auto it = m_buffers.find(handle);
    if (it == m_buffers.end() || !data || size == 0) {
        return;
    }
    auto& gp = it->second;
    if (gp.desc.isDynamic) {
        // Note: if partial update on dynamic buffer is used, we keep full CPU shadow in ProxyBuffers9 so offset=0, full upload is safe
        D3D11_MAPPED_SUBRESOURCE mapped{};
        D3D11_MAP mapMode = (offset == 0) ? D3D11_MAP_WRITE_DISCARD : D3D11_MAP_WRITE_NO_OVERWRITE;
        if (SUCCEEDED(m_context->Map(gp.buffer.Get(), 0, mapMode, 0, &mapped))) {
            std::memcpy(static_cast<uint8_t*>(mapped.pData) + offset, data, size);
            m_context->Unmap(gp.buffer.Get(), 0);
        }
    } else {
        D3D11_BOX box{offset, 0, 0, offset + size, 1, 1};
        m_context->UpdateSubresource(gp.buffer.Get(), 0, &box, data, 0, 0);
    }
}

void DX11Backend::DestroyBuffer(BufferHandle handle) {
    m_buffers.erase(handle);
}

TextureHandle DX11Backend::CreateTexture(const TextureDesc& desc) {
    if (!m_device || desc.width == 0 || desc.height == 0) {
        return 0;
    }

    D3D11_TEXTURE2D_DESC td{};
    td.Width = desc.width;
    td.Height = desc.height;
    td.MipLevels = desc.mipLevels > 0 ? desc.mipLevels : 1;
    td.ArraySize = 1;
    td.Format = ToDXGIFormat(desc.format);
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | (desc.isRenderTarget ? D3D11_BIND_RENDER_TARGET : 0);

    Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
    HRESULT hr = m_device->CreateTexture2D(&td, nullptr, &tex);
    if (FAILED(hr)) {
        SW_LOG_ERROR("CreateTexture2D failed (%ux%u mips=%u fmt=%u hr=0x%08X)",
                     desc.width, desc.height, td.MipLevels, static_cast<uint32_t>(desc.format), hr);
        return 0;
    }

    Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
    hr = m_device->CreateShaderResourceView(tex.Get(), nullptr, &srv);
    if (FAILED(hr)) {
        SW_LOG_ERROR("CreateShaderResourceView failed (0x%08X)", hr);
        return 0;
    }

    TextureHandle h = m_nextHandle++;
    std::lock_guard<std::mutex> lock(m_texMutex);
    m_textures.emplace(h, GPUTexture{desc, td.Format, std::move(tex), std::move(srv)});
    return h;
}

void DX11Backend::UpdateTextureMip(TextureHandle handle, uint32_t mip, const void* data, uint32_t rowPitch) {
    if (!data) return;
    std::lock_guard<std::mutex> lock(m_texMutex);
    auto it = m_textures.find(handle);
    if (it == m_textures.end()) return;

    auto& gt = it->second;
    const uint32_t mipW = std::max(1u, gt.desc.width >> mip);
    const uint32_t mipH = std::max(1u, gt.desc.height >> mip);

    if (IsCompressedFormat(gt.desc.format) || gt.desc.format == RHIFormat::B8G8R8A8_UNorm) {
        m_context->UpdateSubresource(gt.texture.Get(), mip, nullptr, data, rowPitch, 0);
    } else {
        std::vector<uint8_t> expanded;
        ConvertMipToBGRA8(gt.desc.format, mipW, mipH, static_cast<const uint8_t*>(data), rowPitch, expanded);
        m_context->UpdateSubresource(gt.texture.Get(), mip, nullptr, expanded.data(), mipW * 4, 0);
    }
}

void DX11Backend::SetTextureDebugName(TextureHandle handle, const char* name) {
    std::lock_guard<std::mutex> lock(m_texMutex);
    auto it = m_textures.find(handle);
    if (it != m_textures.end() && name) {
        it->second.desc.debugName = name;
    }
}

void DX11Backend::DestroyTexture(TextureHandle handle) {
    std::lock_guard<std::mutex> lock(m_texMutex);
    m_textures.erase(handle);
}

void DX11Backend::Clear(bool color, bool depth, bool stencil, uint32_t argb, float z, uint32_t s) {
    ID3D11RenderTargetView* sceneRtv = GetSceneRTV();
    if (color && sceneRtv) {
        const float rgba[4] = {
            ((argb >> 16) & 0xFF) / 255.0f,
            ((argb >> 8)  & 0xFF) / 255.0f,
            ((argb)       & 0xFF) / 255.0f,
            ((argb >> 24) & 0xFF) / 255.0f
        };
        m_context->ClearRenderTargetView(sceneRtv, rgba);
    }
    if ((depth || stencil) && m_dsv) {
        UINT flags = (depth ? D3D11_CLEAR_DEPTH : 0) | (stencil ? D3D11_CLEAR_STENCIL : 0);
        m_context->ClearDepthStencilView(m_dsv.Get(), flags, z, static_cast<UINT8>(s & 0xFFu));
    }
}

void DX11Backend::BeginFrame() {
    m_stats.drawCalls3D = 0;
    m_stats.drawCallsUI = 0;
    m_stats.triangles3D = 0;
    m_stats.trianglesUI = 0;
    ID3D11RenderTargetView* sceneRtv = GetSceneRTV();
    m_context->OMSetRenderTargets(1, &sceneRtv, m_dsv.Get());
}

void DX11Backend::BindBoundTextures(const FFPState& state) {
    ID3D11ShaderResourceView* srvs[2] = {nullptr, nullptr};
    {
        std::lock_guard<std::mutex> lock(m_texMutex);
        for (int i = 0; i < 2; ++i) {
            if (state.boundTextures[i] != 0) {
                auto it = m_textures.find(state.boundTextures[i]);
                if (it != m_textures.end()) {
                    srvs[i] = it->second.srv.Get();
                }
            }
        }
    }
    m_context->PSSetShaderResources(0, 2, srvs);
}

void DX11Backend::RecordDrawStats(PrimitiveType prim, uint32_t primCount, RenderPass pass) {
    uint32_t tris = 0;
    if (prim == PrimitiveType::TriangleList || prim == PrimitiveType::TriangleStrip || prim == PrimitiveType::TriangleFan) {
        tris = primCount;
    }
    if (pass == RenderPass::UI) {
        m_stats.drawCallsUI++;
        m_stats.trianglesUI += tris;
    } else {
        m_stats.drawCalls3D++;
        m_stats.triangles3D += tris;
    }
}

void DX11Backend::Draw(PrimitiveType prim, BufferHandle vb, uint32_t startVertex, uint32_t primCount, const FFPState& state) {
    if (primCount == 0) return;
    if (state.renderPass == RenderPass::Scene3D && !m_overrides.show3D) return;
    if (state.renderPass == RenderPass::UI      && !m_overrides.showUI) return;

    auto vbIt = m_buffers.find(vb);
    if (vbIt == m_buffers.end()) return;

    const float scaleX = static_cast<float>(m_width)  / static_cast<float>(std::max(1u, m_virtualWidth));
    const float scaleY = static_cast<float>(m_height) / static_cast<float>(std::max(1u, m_virtualHeight));
    if (!m_pipeline.BindStateAndConstants(state, m_overrides, state.vertexStride, scaleX, scaleY)) return;
    BindBoundTextures(state);

    ID3D11Buffer* buf = vbIt->second.buffer.Get();
    UINT stride = state.vertexStride;
    UINT offset = 0;
    m_context->IASetVertexBuffers(0, 1, &buf, &stride, &offset);

    if (prim == PrimitiveType::TriangleFan) {
        const uint32_t idxCount = primCount * 3;
        std::vector<uint32_t> fanIndices(idxCount);
        for (uint32_t i = 0; i < primCount; ++i) {
            fanIndices[i * 3 + 0] = startVertex;
            fanIndices[i * 3 + 1] = startVertex + i + 1;
            fanIndices[i * 3 + 2] = startVertex + i + 2;
        }
        uint32_t ibOff = 0;
        if (!m_pipeline.UploadDynamicIndices(fanIndices.data(), idxCount * 4, ibOff)) return;
        m_context->IASetIndexBuffer(m_pipeline.GetDynamicIB(), DXGI_FORMAT_R32_UINT, ibOff);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->DrawIndexed(idxCount, 0, 0);
    } else {
        m_context->IASetPrimitiveTopology(ToD3D11Topology(prim));
        m_context->Draw(PrimCountToVertexCount(prim, primCount), startVertex);
    }
    RecordDrawStats(prim, primCount, state.renderPass);
}

void DX11Backend::DrawIndexed(PrimitiveType prim, BufferHandle vb, BufferHandle ib, int32_t baseVertex, uint32_t startIndex, uint32_t primCount, const FFPState& state) {
    if (primCount == 0) return;
    if (state.renderPass == RenderPass::Scene3D && !m_overrides.show3D) return;
    if (state.renderPass == RenderPass::UI      && !m_overrides.showUI) return;

    auto vbIt = m_buffers.find(vb);
    auto ibIt = m_buffers.find(ib);
    if (vbIt == m_buffers.end() || ibIt == m_buffers.end()) return;

    const float scaleX = static_cast<float>(m_width)  / static_cast<float>(std::max(1u, m_virtualWidth));
    const float scaleY = static_cast<float>(m_height) / static_cast<float>(std::max(1u, m_virtualHeight));
    if (!m_pipeline.BindStateAndConstants(state, m_overrides, state.vertexStride, scaleX, scaleY)) return;
    BindBoundTextures(state);

    ID3D11Buffer* vbuf = vbIt->second.buffer.Get();
    UINT stride = state.vertexStride;
    UINT offset = 0;
    m_context->IASetVertexBuffers(0, 1, &vbuf, &stride, &offset);

    DXGI_FORMAT idxFmt = ibIt->second.desc.index32Bit ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT;
    m_context->IASetIndexBuffer(ibIt->second.buffer.Get(), idxFmt, 0);
    m_context->IASetPrimitiveTopology(ToD3D11Topology(prim));
    m_context->DrawIndexed(PrimCountToVertexCount(prim, primCount), startIndex, baseVertex);
    RecordDrawStats(prim, primCount, state.renderPass);
}

void DX11Backend::DrawUser(PrimitiveType prim, const void* vdata, uint32_t vcount, uint32_t stride, const void* idata, uint32_t icount, bool index32, const FFPState& state) {
    if (!vdata || vcount == 0 || stride == 0) return;
    if (state.renderPass == RenderPass::Scene3D && !m_overrides.show3D) return;
    if (state.renderPass == RenderPass::UI      && !m_overrides.showUI) return;

    uint32_t vbOff = 0;
    if (!m_pipeline.UploadDynamicVertices(vdata, vcount * stride, vbOff)) return;

    const float scaleX = static_cast<float>(m_width)  / static_cast<float>(std::max(1u, m_virtualWidth));
    const float scaleY = static_cast<float>(m_height) / static_cast<float>(std::max(1u, m_virtualHeight));
    if (!m_pipeline.BindStateAndConstants(state, m_overrides, stride, scaleX, scaleY)) return;
    BindBoundTextures(state);

    ID3D11Buffer* vbuf = m_pipeline.GetDynamicVB();
    UINT s = stride;
    UINT off = vbOff;
    m_context->IASetVertexBuffers(0, 1, &vbuf, &s, &off);

    uint32_t primCount = 0;
    if (idata && icount > 0) {
        uint32_t ibOff = 0;
        const uint32_t idxBytes = icount * (index32 ? 4u : 2u);
        if (!m_pipeline.UploadDynamicIndices(idata, idxBytes, ibOff)) return;
        m_context->IASetIndexBuffer(m_pipeline.GetDynamicIB(), index32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT, ibOff);
        m_context->IASetPrimitiveTopology(ToD3D11Topology(prim));
        m_context->DrawIndexed(icount, 0, 0);
        primCount = (prim == PrimitiveType::TriangleList) ? (icount / 3) : (icount > 2 ? icount - 2 : 0);
    } else if (prim == PrimitiveType::TriangleFan) {
        if (vcount < 3) return;
        primCount = vcount - 2;
        const uint32_t idxCount = primCount * 3;
        std::vector<uint16_t> fan(idxCount);
        for (uint32_t i = 0; i < primCount; ++i) {
            fan[i * 3 + 0] = 0;
            fan[i * 3 + 1] = static_cast<uint16_t>(i + 1);
            fan[i * 3 + 2] = static_cast<uint16_t>(i + 2);
        }
        uint32_t ibOff = 0;
        if (!m_pipeline.UploadDynamicIndices(fan.data(), idxCount * 2, ibOff)) return;
        m_context->IASetIndexBuffer(m_pipeline.GetDynamicIB(), DXGI_FORMAT_R16_UINT, ibOff);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->DrawIndexed(idxCount, 0, 0);
    } else {
        m_context->IASetPrimitiveTopology(ToD3D11Topology(prim));
        m_context->Draw(vcount, 0);
        switch (prim) {
        case PrimitiveType::PointList:     primCount = vcount; break;
        case PrimitiveType::LineList:      primCount = vcount / 2; break;
        case PrimitiveType::LineStrip:     primCount = vcount > 1 ? vcount - 1 : 0; break;
        case PrimitiveType::TriangleList:  primCount = vcount / 3; break;
        case PrimitiveType::TriangleStrip: primCount = vcount > 2 ? vcount - 2 : 0; break;
        default: break;
        }
    }
    RecordDrawStats(prim, primCount, state.renderPass);
}

void DX11Backend::EndFrameAndPresent(const std::function<void()>& overlayCallback) {
    if (m_postProcess.IsReady() && m_hdrSrv && m_rtv) {
        m_context->OMSetRenderTargets(0, nullptr, nullptr);
        if (m_msaaSamples > 1 && m_hdrMsaaTex && m_hdrTex) {
            m_context->ResolveSubresource(m_hdrTex.Get(), 0, m_hdrMsaaTex.Get(), 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
        }
        m_postProcess.Execute(m_hdrSrv.Get(), m_rtv.Get(), m_width, m_height, m_overrides);
    }

    if (overlayCallback) {
        m_context->OMSetRenderTargets(1, m_rtv.GetAddressOf(), nullptr);
        D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f};
        m_context->RSSetViewports(1, &vp);
        overlayCallback();
    }

    UINT syncInterval = m_overrides.vsync ? 1u : 0u;
    UINT presentFlags = (!m_overrides.vsync && m_allowTearing) ? DXGI_PRESENT_ALLOW_TEARING : 0u;
    m_swapChain->Present(syncInterval, presentFlags);

    if (m_overrides.msaaSamples != m_requestedMsaaSamples) {
        RecreateSceneTargets(m_width, m_height);
    }

    // Update FPS / frame time
    auto now = std::chrono::steady_clock::now();
    float dt = std::chrono::duration<float>(now - m_lastFrameTime).count();
    m_lastFrameTime = now;
    m_fpsAccum += dt;
    m_fpsFrames++;
    if (m_fpsAccum >= 0.25f) {
        m_stats.fps = static_cast<float>(m_fpsFrames) / m_fpsAccum;
        m_stats.frameMs = (m_fpsAccum / static_cast<float>(m_fpsFrames)) * 1000.0f;
        m_fpsAccum = 0.0f;
        m_fpsFrames = 0;
    }

    {
        std::lock_guard<std::mutex> lock(m_texMutex);
        m_stats.activeTextureCount = static_cast<uint32_t>(m_textures.size());
    }
}

bool DX11Backend::InitImGui() {
    if (!m_device || !m_context) return false;
    return ImGui_ImplDX11_Init(m_device.Get(), m_context.Get());
}

void DX11Backend::ShutdownImGui() {
    ImGui_ImplDX11_Shutdown();
}

void DX11Backend::BeginImGuiFrame() {
    ImGui_ImplDX11_NewFrame();
}

void DX11Backend::RenderImGuiDrawData(void* drawData) {
    if (drawData) {
        ImGui_ImplDX11_RenderDrawData(static_cast<ImDrawData*>(drawData));
    }
}

FrameStats DX11Backend::GetStats() const {
    return m_stats;
}

std::vector<TextureInfoEntry> DX11Backend::GetTextureList() const {
    std::lock_guard<std::mutex> lock(m_texMutex);
    std::vector<TextureInfoEntry> list;
    list.reserve(m_textures.size());
    for (const auto& [h, gt] : m_textures) {
        list.push_back({h, gt.desc.width, gt.desc.height, gt.desc.mipLevels, gt.desc.format, gt.desc.debugName});
    }
    std::sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.handle < b.handle; });
    return list;
}

} // namespace sw
