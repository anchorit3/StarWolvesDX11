#include "DX12BridgeBackend.h"
#include "../config/Config.h"
#include "../config/Logger.h"

#include <imgui.h>
#include <imgui_impl_dx12.h>
#include <algorithm>
#include <cstdio>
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

uint32_t ComputeMipDataBytes(RHIFormat fmt, uint32_t baseW, uint32_t baseH, uint32_t mip, uint32_t rowPitch) {
    const uint32_t mipH = std::max(1u, baseH >> mip);
    (void)baseW;
    if (fmt == RHIFormat::BC1_UNorm || fmt == RHIFormat::BC2_UNorm ||
        fmt == RHIFormat::BC3_UNorm || fmt == RHIFormat::BC7_UNorm) {
        const uint32_t blockRows = std::max(1u, (mipH + 3u) / 4u);
        return blockRows * rowPitch;
    }
    return mipH * rowPitch;
}

void TransitionBarrier(ID3D12GraphicsCommandList* cmd, ID3D12Resource* res,
                       D3D12_RESOURCE_STATES& curState, D3D12_RESOURCE_STATES newState) {
    if (!res || curState == newState) return;
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = curState;
    b.Transition.StateAfter = newState;
    cmd->ResourceBarrier(1, &b);
    curState = newState;
}

} // namespace

DX12BridgeBackend::~DX12BridgeBackend() {
    Shutdown();
}

D3D12_CPU_DESCRIPTOR_HANDLE DX12BridgeBackend::GetRtvCpu(uint32_t slot) const {
    D3D12_CPU_DESCRIPTOR_HANDLE h = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(slot) * m_rtvDescInc;
    return h;
}

void DX12BridgeBackend::WaitForFenceValue(uint64_t val) {
    if (!m_fence || val == 0) return;
    if (m_fence->GetCompletedValue() < val) {
        m_fence->SetEventOnCompletion(val, m_fenceEvent);
        WaitForSingleObject(m_fenceEvent, INFINITE);
    }
}

void DX12BridgeBackend::WaitForGpu() {
    if (!m_cmdQueue || !m_fence) return;
    const uint64_t sig = ++m_fenceValue;
    if (SUCCEEDED(m_cmdQueue->Signal(m_fence.Get(), sig))) {
        WaitForFenceValue(sig);
    }
}

void DX12BridgeBackend::ApplyWindowMode(HWND hwnd, uint32_t width, uint32_t height, bool windowed, bool preservePos) {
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
        return;
    }

    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    int posX = 0, posY = 0;
    if (GetMonitorInfoA(mon, &mi)) {
        const int workW = mi.rcWork.right - mi.rcWork.left;
        const int workH = mi.rcWork.bottom - mi.rcWork.top;
        posX = mi.rcWork.left + std::max(0, (workW - winW) / 2);
        posY = mi.rcWork.top + std::max(0, (workH - winH) / 2);
    }

    SetWindowPos(hwnd, HWND_NOTOPMOST, posX, posY, winW, winH,
                 SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
}

void DX12BridgeBackend::CreateBackBufferRTVs() {
    for (uint32_t i = 0; i < kFrameCount; ++i) {
        m_backBuffers[i].Reset();
        m_backBufferStates[i] = D3D12_RESOURCE_STATE_PRESENT;
        if (SUCCEEDED(m_swapChain->GetBuffer(i, __uuidof(ID3D12Resource),
                                             reinterpret_cast<void**>(m_backBuffers[i].GetAddressOf())))) {
            m_device->CreateRenderTargetView(m_backBuffers[i].Get(), nullptr, GetRtvCpu(i));
        }
    }
}

bool DX12BridgeBackend::InitPresenterDX12() {
    m_dxgiMod  = LoadSystemDLL("dxgi.dll");
    m_d3d12Mod = LoadSystemDLL("d3d12.dll");
    if (!m_dxgiMod || !m_d3d12Mod) {
        SW_LOG_ERROR("DX12BridgeBackend: failed to load system dxgi.dll or d3d12.dll");
        return false;
    }

    using PFN_CreateDXGIFactory2 = HRESULT(WINAPI*)(UINT, REFIID, void**);
    using PFN_CreateDXGIFactory1 = HRESULT(WINAPI*)(REFIID, void**);
    auto fnCreateFactory2 = reinterpret_cast<PFN_CreateDXGIFactory2>(GetProcAddress(m_dxgiMod, "CreateDXGIFactory2"));
    auto fnCreateFactory1 = reinterpret_cast<PFN_CreateDXGIFactory1>(GetProcAddress(m_dxgiMod, "CreateDXGIFactory1"));
    auto fnCreateDevice12 = reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(m_d3d12Mod, "D3D12CreateDevice"));
    if (!fnCreateDevice12 || (!fnCreateFactory2 && !fnCreateFactory1)) {
        return false;
    }

    HRESULT hr = fnCreateFactory2
        ? fnCreateFactory2(0, __uuidof(IDXGIFactory4), reinterpret_cast<void**>(m_factory.GetAddressOf()))
        : fnCreateFactory1(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(m_factory.GetAddressOf()));
    if (FAILED(hr) || !m_factory) {
        SW_LOG_ERROR("DX12BridgeBackend: CreateDXGIFactory4 failed (0x%08X)", hr);
        return false;
    }

    hr = fnCreateDevice12(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device),
                          reinterpret_cast<void**>(m_device.GetAddressOf()));
    if (FAILED(hr) || !m_device) {
        SW_LOG_ERROR("DX12BridgeBackend: D3D12CreateDevice failed (0x%08X)", hr);
        return false;
    }

    Microsoft::WRL::ComPtr<IDXGIFactory5> factory5;
    if (SUCCEEDED(m_factory.As(&factory5))) {
        BOOL tearing = FALSE;
        if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing)))) {
            m_allowTearing = (tearing == TRUE);
        }
    }

    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    if (FAILED(m_device->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue),
                                            reinterpret_cast<void**>(m_cmdQueue.GetAddressOf())))) {
        return false;
    }

    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc{};
    rtvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rtvDesc.NumDescriptors = kFrameCount;
    if (FAILED(m_device->CreateDescriptorHeap(&rtvDesc, __uuidof(ID3D12DescriptorHeap),
                                              reinterpret_cast<void**>(m_rtvHeap.GetAddressOf())))) {
        return false;
    }
    m_rtvDescInc = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);

    D3D12_DESCRIPTOR_HEAP_DESC srvDesc{};
    srvDesc.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    srvDesc.NumDescriptors = 1;
    srvDesc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(m_device->CreateDescriptorHeap(&srvDesc, __uuidof(ID3D12DescriptorHeap),
                                              reinterpret_cast<void**>(m_imguiSrvHeap.GetAddressOf())))) {
        return false;
    }

    for (uint32_t i = 0; i < kFrameCount; ++i) {
        if (FAILED(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                    __uuidof(ID3D12CommandAllocator),
                                                    reinterpret_cast<void**>(m_frames[i].cmdAlloc.GetAddressOf())))) {
            return false;
        }
    }

    if (FAILED(m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_frames[0].cmdAlloc.Get(),
                                           nullptr, __uuidof(ID3D12GraphicsCommandList),
                                           reinterpret_cast<void**>(m_cmdList.GetAddressOf())))) {
        return false;
    }
    m_cmdList->Close();

    if (FAILED(m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence),
                                     reinterpret_cast<void**>(m_fence.GetAddressOf())))) {
        return false;
    }
    m_fenceEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    if (!m_fenceEvent) return false;

    ApplyWindowMode(m_hwnd, m_width, m_height, m_windowed);

    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.Width = m_width;
    scd.Height = m_height;
    scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.SampleDesc.Count = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount = kFrameCount;
    scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.Scaling = DXGI_SCALING_STRETCH;
    scd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    scd.Flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

    Microsoft::WRL::ComPtr<IDXGISwapChain1> swap1;
    hr = m_factory->CreateSwapChainForHwnd(m_cmdQueue.Get(), m_hwnd, &scd, nullptr, nullptr, &swap1);
    if (FAILED(hr) || FAILED(swap1.As(&m_swapChain))) {
        SW_LOG_ERROR("DX12BridgeBackend: CreateSwapChainForHwnd failed (0x%08X)", hr);
        return false;
    }
    m_factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER);
    CreateBackBufferRTVs();
    return true;
}

bool DX12BridgeBackend::ReopenSharedTextureFromHeader() {
    if (!m_device || !m_hdr || !m_hdr->sharedTexHandleInClient) return false;

    m_sharedTex.Reset();
    HANDLE texNt = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(m_hdr->sharedTexHandleInClient));
    HRESULT hr = m_device->OpenSharedHandle(texNt, __uuidof(ID3D12Resource),
                                            reinterpret_cast<void**>(m_sharedTex.GetAddressOf()));
    CloseHandle(texNt);
    m_hdr->sharedTexHandleInClient = 0;

    if (FAILED(hr) || !m_sharedTex) {
        SW_LOG_ERROR("DX12BridgeBackend: OpenSharedHandle(tex) failed (0x%08X)", hr);
        return false;
    }
    m_openSharedGen = m_hdr->sharedTargetGeneration;
    return true;
}

bool DX12BridgeBackend::OpenSharedHostObjects() {
    if (!m_device || !m_hdr || !m_hdr->sharedFenceHandleInClient) return false;

    HANDLE fenceNt = reinterpret_cast<HANDLE>(static_cast<uintptr_t>(m_hdr->sharedFenceHandleInClient));
    HRESULT hr = m_device->OpenSharedHandle(fenceNt, __uuidof(ID3D12Fence),
                                            reinterpret_cast<void**>(m_sharedFence.GetAddressOf()));
    CloseHandle(fenceNt);
    m_hdr->sharedFenceHandleInClient = 0;

    if (FAILED(hr) || !m_sharedFence) {
        SW_LOG_ERROR("DX12BridgeBackend: OpenSharedHandle(fence) failed (0x%08X)", hr);
        return false;
    }
    return ReopenSharedTextureFromHeader();
}

bool DX12BridgeBackend::Init(HWND hwnd, uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight, bool windowed) {
    m_hwnd = hwnd;
    m_width = width > 0 ? width : 1280;
    m_height = height > 0 ? height : 720;
    m_virtualWidth = virtualWidth > 0 ? virtualWidth : m_width;
    m_virtualHeight = virtualHeight > 0 ? virtualHeight : m_height;
    m_windowed = windowed;

    const auto& cfg = Config::Get();
    m_overrides.vsync = cfg.vsync;
    m_overrides.forceAnisotropy = cfg.forceAnisotropy;
    m_overrides.msaaSamples = cfg.msaaSamples;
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

    m_overrides.rtEnabled            = cfg.rtEnabled;
    m_overrides.rtShadows            = cfg.rtShadows;
    m_overrides.rtAO                 = cfg.rtAO;
    m_overrides.rtReflections        = cfg.rtReflections;
    m_overrides.rtDynamicLights      = cfg.rtDynamicLights;
    m_overrides.rtShadowSamples      = cfg.rtShadowSamples;
    m_overrides.rtAOSamples          = cfg.rtAOSamples;
    m_overrides.rtShadowStrength     = cfg.rtShadowStrength;
    m_overrides.rtShadowSoftness     = cfg.rtShadowSoftness;
    m_overrides.rtAOStrength         = cfg.rtAOStrength;
    m_overrides.rtAORadius           = cfg.rtAORadius;
    m_overrides.rtReflectionStrength = cfg.rtReflectionStrength;
    m_overrides.rtDynLightStrength   = cfg.rtDynLightStrength;

    const std::string hostExe = cfg.dllDirectory + "dx12_host64\\sw_dx12_host64.exe";
    if (GetFileAttributesA(hostExe.c_str()) == INVALID_FILE_ATTRIBUTES) {
        SW_LOG_INFO("DX12BridgeBackend: 64-bit host not found at '%s'", hostExe.c_str());
        return false;
    }

    const DWORD pid = GetCurrentProcessId();
    char shmName[96] = {};
    char evC2HName[96] = {};
    char evH2CName[96] = {};
    std::snprintf(shmName,   sizeof(shmName),   "Local\\StarWolvesDX12Bridge_%lu", pid);
    std::snprintf(evC2HName, sizeof(evC2HName), "Local\\StarWolvesDX12C2H_%lu", pid);
    std::snprintf(evH2CName, sizeof(evH2CName), "Local\\StarWolvesDX12H2C_%lu", pid);

    m_shmMap = CreateFileMappingA(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                                  0, ipc::kBridgeShmSize, shmName);
    if (!m_shmMap) {
        SW_LOG_ERROR("DX12BridgeBackend: CreateFileMappingA failed (%lu)", GetLastError());
        return false;
    }

    m_shmBase = static_cast<uint8_t*>(MapViewOfFile(m_shmMap, FILE_MAP_ALL_ACCESS, 0, 0, ipc::kBridgeShmSize));
    if (!m_shmBase) {
        SW_LOG_ERROR("DX12BridgeBackend: MapViewOfFile failed (%lu)", GetLastError());
        Shutdown();
        return false;
    }

    std::memset(m_shmBase, 0, ipc::kBridgeHeaderSize);
    m_hdr = reinterpret_cast<ipc::BridgeShmHeader*>(m_shmBase);
    m_hdr->magic         = ipc::kBridgeMagic;
    m_hdr->version       = ipc::kBridgeVersion;
    m_hdr->clientPid     = pid;
    m_hdr->width         = m_width;
    m_hdr->height        = m_height;
    m_hdr->virtualWidth  = m_virtualWidth;
    m_hdr->virtualHeight = m_virtualHeight;
    m_hdr->windowed      = m_windowed ? 1u : 0u;
    m_hdr->overrides     = ipc::ToBridgeOverrides(m_overrides);
    std::strncpy(m_hdr->gameDir, cfg.dllDirectory.c_str(), sizeof(m_hdr->gameDir) - 1);

    m_evC2H = CreateEventA(nullptr, FALSE, FALSE, evC2HName);
    m_evH2C = CreateEventA(nullptr, FALSE, FALSE, evH2CName);
    if (!m_evC2H || !m_evH2C) {
        SW_LOG_ERROR("DX12BridgeBackend: CreateEventA failed");
        Shutdown();
        return false;
    }

    std::string cmdLine = "\"" + hostExe + "\" --shm=\"" + shmName +
                          "\" --ev-c2h=\"" + evC2HName + "\" --ev-h2c=\"" + evH2CName + "\"";
    std::vector<char> cmdBuf(cmdLine.begin(), cmdLine.end());
    cmdBuf.push_back('\0');

    STARTUPINFOA si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    const std::string hostDir = cfg.dllDirectory + "dx12_host64";
    if (!CreateProcessA(hostExe.c_str(), cmdBuf.data(), nullptr, nullptr, FALSE,
                        CREATE_NO_WINDOW, nullptr, hostDir.c_str(), &si, &pi)) {
        SW_LOG_ERROR("DX12BridgeBackend: CreateProcessA failed (%lu)", GetLastError());
        Shutdown();
        return false;
    }
    CloseHandle(pi.hThread);
    m_hostProc = pi.hProcess;

    HANDLE waits[2] = { m_evH2C, m_hostProc };
    DWORD waitRes = WaitForMultipleObjects(2, waits, FALSE, 8000);
    if (waitRes != WAIT_OBJECT_0 || !m_hdr->hostReady || m_hdr->hostError) {
        SW_LOG_ERROR("DX12BridgeBackend: 64-bit host init failed (wait=%lu ready=%u err=%u)",
                     waitRes, m_hdr->hostReady, m_hdr->hostError);
        Shutdown();
        return false;
    }

    m_backendName = m_hdr->hostBackendName[0] ? m_hdr->hostBackendName : "Direct3D 12 x64 Bridge";
    m_stats = ipc::FromBridgeStats(m_hdr->stats);
    m_stats.borderless = !m_windowed;

    if (!InitPresenterDX12() || !OpenSharedHostObjects()) {
        SW_LOG_ERROR("DX12BridgeBackend: 32-bit presenter or shared handle open failed");
        Shutdown();
        return false;
    }

    m_lastFrameTime = std::chrono::steady_clock::now();
    SW_LOG_INFO("DX12BridgeBackend ready: %s (DXR tier=%u, %ux%u, virtual=%ux%u)",
                m_backendName.c_str(), m_hdr->dxrTier, m_width, m_height, m_virtualWidth, m_virtualHeight);
    return true;
}

uint8_t* DX12BridgeBackend::BeginAppendCommand(ipc::BridgeCmdType type, uint32_t payloadBytes) {
    if (!m_hdr || m_hostBroken) return nullptr;
    const uint32_t alignedPayload = ipc::AlignBridgeUp(payloadBytes, 8u);
    const uint32_t totalNeeded = static_cast<uint32_t>(sizeof(ipc::BridgeCmdHeader)) + alignedPayload;
    if (totalNeeded > ipc::kBridgeCmdCapacity) {
        return nullptr;
    }
    if (m_hdr->cmdBytesUsed + totalNeeded > ipc::kBridgeCmdCapacity - 4096u) {
        if (!FlushToHost(true)) {
            return nullptr;
        }
    }
    uint8_t* cmdBase = m_shmBase + ipc::kBridgeHeaderSize;
    auto* ch = reinterpret_cast<ipc::BridgeCmdHeader*>(cmdBase + m_hdr->cmdBytesUsed);
    ch->type = type;
    ch->payloadBytes = payloadBytes;
    uint8_t* payload = cmdBase + m_hdr->cmdBytesUsed + sizeof(ipc::BridgeCmdHeader);
    m_hdr->cmdBytesUsed += totalNeeded;
    return payload;
}

bool DX12BridgeBackend::FlushToHost(bool isFlushOnly) {
    if (!m_hdr || !m_evC2H || !m_evH2C || !m_hostProc || m_hostBroken) return false;
    m_hdr->cmdIsFlushOnly = isFlushOnly ? 1u : 0u;
    m_hdr->overrides = ipc::ToBridgeOverrides(m_overrides);
    SetEvent(m_evC2H);

    HANDLE waits[2] = { m_evH2C, m_hostProc };
    DWORD w = WaitForMultipleObjects(2, waits, FALSE, 15000);
    if (w != WAIT_OBJECT_0) {
        SW_LOG_ERROR("DX12BridgeBackend: 64-bit host wait failed (w=%lu)", w);
        m_hostBroken = true;
        return false;
    }
    return true;
}

bool DX12BridgeBackend::Resize(uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight, bool windowed) {
    if (!m_swapChain || width == 0 || height == 0 || m_hostBroken) return false;

    WaitForGpu();
    const bool wasWindowed = m_windowed;
    m_width = width;
    m_height = height;
    m_virtualWidth = virtualWidth > 0 ? virtualWidth : m_width;
    m_virtualHeight = virtualHeight > 0 ? virtualHeight : m_height;
    m_windowed = windowed;

    m_sharedTex.Reset();
    for (auto& bb : m_backBuffers) bb.Reset();

    auto* p = reinterpret_cast<ipc::BridgeResizeCmd*>(
        BeginAppendCommand(ipc::BridgeCmdType::Resize, sizeof(ipc::BridgeResizeCmd)));
    if (!p) return false;
    p->width         = m_width;
    p->height        = m_height;
    p->virtualWidth  = m_virtualWidth;
    p->virtualHeight = m_virtualHeight;
    if (!FlushToHost(false)) return false;

    ReopenSharedTextureFromHeader();
    ApplyWindowMode(m_hwnd, m_width, m_height, m_windowed, wasWindowed && windowed);

    UINT flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    HRESULT hr = m_swapChain->ResizeBuffers(0, m_width, m_height, DXGI_FORMAT_UNKNOWN, flags);
    if (FAILED(hr)) {
        SW_LOG_ERROR("DX12BridgeBackend: SwapChain ResizeBuffers failed (0x%08X)", hr);
        return false;
    }
    CreateBackBufferRTVs();
    m_stats = ipc::FromBridgeStats(m_hdr->stats);
    m_stats.borderless = !m_windowed;
    return true;
}

void DX12BridgeBackend::Shutdown() {
    WaitForGpu();

    if (m_hdr && m_evC2H && m_evH2C && m_hostProc && !m_hostBroken) {
        m_hdr->shutdownRequested = 1;
        BeginAppendCommand(ipc::BridgeCmdType::Shutdown, 0);
        SetEvent(m_evC2H);
        WaitForSingleObject(m_hostProc, 2000);
    }

    m_sharedTex.Reset();
    m_sharedFence.Reset();
    for (auto& bb : m_backBuffers) bb.Reset();
    for (auto& fc : m_frames) fc.cmdAlloc.Reset();
    if (m_fenceEvent) {
        CloseHandle(m_fenceEvent);
        m_fenceEvent = nullptr;
    }
    m_fence.Reset();
    m_cmdList.Reset();
    m_imguiSrvHeap.Reset();
    m_rtvHeap.Reset();
    m_swapChain.Reset();
    m_cmdQueue.Reset();
    m_device.Reset();
    m_factory.Reset();

    if (m_hostProc) {
        if (WaitForSingleObject(m_hostProc, 500) == WAIT_TIMEOUT) {
            TerminateProcess(m_hostProc, 0);
        }
        CloseHandle(m_hostProc);
        m_hostProc = nullptr;
    }
    if (m_evC2H) { CloseHandle(m_evC2H); m_evC2H = nullptr; }
    if (m_evH2C) { CloseHandle(m_evH2C); m_evH2C = nullptr; }
    if (m_shmBase) { UnmapViewOfFile(m_shmBase); m_shmBase = nullptr; }
    if (m_shmMap) { CloseHandle(m_shmMap); m_shmMap = nullptr; }
    m_hdr = nullptr;
}

BufferHandle DX12BridgeBackend::CreateBuffer(const BufferDesc& desc, const void* initialData) {
    if (desc.sizeBytes == 0 || m_hostBroken) return 0;
    const BufferHandle h = m_nextHandle++;
    const uint32_t dataBytes = initialData ? desc.sizeBytes : 0u;
    const uint32_t totalPayload = static_cast<uint32_t>(sizeof(ipc::BridgeCreateBufferCmd)) + dataBytes;
    uint8_t* mem = BeginAppendCommand(ipc::BridgeCmdType::CreateBuffer, totalPayload);
    if (!mem) return 0;

    auto* cmd = reinterpret_cast<ipc::BridgeCreateBufferCmd*>(mem);
    cmd->handle         = h;
    cmd->sizeBytes      = desc.sizeBytes;
    cmd->isIndex        = desc.isIndex ? 1 : 0;
    cmd->isDynamic      = desc.isDynamic ? 1 : 0;
    cmd->index32Bit     = desc.index32Bit ? 1 : 0;
    cmd->hasInitialData = initialData ? 1 : 0;
    if (initialData) {
        std::memcpy(mem + sizeof(*cmd), initialData, desc.sizeBytes);
    }
    return h;
}

void DX12BridgeBackend::UpdateBuffer(BufferHandle handle, uint32_t offset, uint32_t size, const void* data) {
    if (!data || size == 0 || handle == 0 || m_hostBroken) return;
    const uint32_t totalPayload = static_cast<uint32_t>(sizeof(ipc::BridgeUpdateBufferCmd)) + size;
    uint8_t* mem = BeginAppendCommand(ipc::BridgeCmdType::UpdateBuffer, totalPayload);
    if (!mem) return;

    auto* cmd = reinterpret_cast<ipc::BridgeUpdateBufferCmd*>(mem);
    cmd->handle    = handle;
    cmd->offset    = offset;
    cmd->sizeBytes = size;
    std::memcpy(mem + sizeof(*cmd), data, size);
}

void DX12BridgeBackend::DestroyBuffer(BufferHandle handle) {
    if (handle == 0 || m_hostBroken) return;
    auto* cmd = reinterpret_cast<ipc::BridgeDestroyHandleCmd*>(
        BeginAppendCommand(ipc::BridgeCmdType::DestroyBuffer, sizeof(ipc::BridgeDestroyHandleCmd)));
    if (cmd) cmd->handle = handle;
}

TextureHandle DX12BridgeBackend::CreateTexture(const TextureDesc& desc) {
    if (desc.width == 0 || desc.height == 0 || m_hostBroken) return 0;
    const TextureHandle h = m_nextHandle++;
    {
        std::lock_guard<std::mutex> lock(m_texMutex);
        m_texMeta.emplace(h, LocalTexMeta{desc});
    }

    auto* cmd = reinterpret_cast<ipc::BridgeCreateTextureCmd*>(
        BeginAppendCommand(ipc::BridgeCmdType::CreateTexture, sizeof(ipc::BridgeCreateTextureCmd)));
    if (!cmd) return h;

    std::memset(cmd, 0, sizeof(*cmd));
    cmd->handle         = h;
    cmd->width          = desc.width;
    cmd->height         = desc.height;
    cmd->mipLevels      = desc.mipLevels;
    cmd->format         = static_cast<uint32_t>(desc.format);
    cmd->isRenderTarget = desc.isRenderTarget ? 1 : 0;
    cmd->isDynamic      = desc.isDynamic ? 1 : 0;
    if (!desc.debugName.empty()) {
        std::strncpy(cmd->debugName, desc.debugName.c_str(), sizeof(cmd->debugName) - 1);
    }
    return h;
}

void DX12BridgeBackend::UpdateTextureMip(TextureHandle handle, uint32_t mip, const void* data, uint32_t rowPitch) {
    if (!data || handle == 0 || m_hostBroken) return;
    RHIFormat fmt = RHIFormat::B8G8R8A8_UNorm;
    uint32_t baseW = 1, baseH = 1;
    {
        std::lock_guard<std::mutex> lock(m_texMutex);
        auto it = m_texMeta.find(handle);
        if (it == m_texMeta.end()) return;
        fmt = it->second.desc.format;
        baseW = it->second.desc.width;
        baseH = it->second.desc.height;
    }

    const uint32_t dataBytes = ComputeMipDataBytes(fmt, baseW, baseH, mip, rowPitch);
    const uint32_t totalPayload = static_cast<uint32_t>(sizeof(ipc::BridgeUpdateTextureMipCmd)) + dataBytes;
    uint8_t* mem = BeginAppendCommand(ipc::BridgeCmdType::UpdateTextureMip, totalPayload);
    if (!mem) return;

    auto* cmd = reinterpret_cast<ipc::BridgeUpdateTextureMipCmd*>(mem);
    cmd->handle    = handle;
    cmd->mip       = mip;
    cmd->rowPitch  = rowPitch;
    cmd->dataBytes = dataBytes;
    std::memcpy(mem + sizeof(*cmd), data, dataBytes);
}

void DX12BridgeBackend::SetTextureDebugName(TextureHandle handle, const char* name) {
    if (handle == 0 || !name) return;
    {
        std::lock_guard<std::mutex> lock(m_texMutex);
        auto it = m_texMeta.find(handle);
        if (it != m_texMeta.end()) it->second.desc.debugName = name;
    }
    if (m_hostBroken) return;
    auto* cmd = reinterpret_cast<ipc::BridgeSetTexNameCmd*>(
        BeginAppendCommand(ipc::BridgeCmdType::SetTextureDebugName, sizeof(ipc::BridgeSetTexNameCmd)));
    if (cmd) {
        std::memset(cmd, 0, sizeof(*cmd));
        cmd->handle = handle;
        std::strncpy(cmd->name, name, sizeof(cmd->name) - 1);
    }
}

void DX12BridgeBackend::DestroyTexture(TextureHandle handle) {
    if (handle == 0) return;
    {
        std::lock_guard<std::mutex> lock(m_texMutex);
        m_texMeta.erase(handle);
    }
    if (m_hostBroken) return;
    auto* cmd = reinterpret_cast<ipc::BridgeDestroyHandleCmd*>(
        BeginAppendCommand(ipc::BridgeCmdType::DestroyTexture, sizeof(ipc::BridgeDestroyHandleCmd)));
    if (cmd) cmd->handle = handle;
}

void DX12BridgeBackend::Clear(bool color, bool depth, bool stencil, uint32_t argb, float z, uint32_t s) {
    auto* cmd = reinterpret_cast<ipc::BridgeClearCmd*>(
        BeginAppendCommand(ipc::BridgeCmdType::Clear, sizeof(ipc::BridgeClearCmd)));
    if (!cmd) return;
    cmd->color   = color ? 1 : 0;
    cmd->depth   = depth ? 1 : 0;
    cmd->stencil = stencil ? 1 : 0;
    cmd->pad     = 0;
    cmd->argb    = argb;
    cmd->z       = z;
    cmd->s       = s;
}

void DX12BridgeBackend::BeginFrame() {
    BeginAppendCommand(ipc::BridgeCmdType::BeginFrame, 0);
}

void DX12BridgeBackend::Draw(PrimitiveType prim, BufferHandle vb, uint32_t startVertex, uint32_t primCount, const FFPState& state) {
    if (primCount == 0 || m_hostBroken) return;
    auto* cmd = reinterpret_cast<ipc::BridgeDrawCmd*>(
        BeginAppendCommand(ipc::BridgeCmdType::Draw, sizeof(ipc::BridgeDrawCmd)));
    if (!cmd) return;
    cmd->prim        = static_cast<uint32_t>(prim);
    cmd->vb          = vb;
    cmd->startVertex = startVertex;
    cmd->primCount   = primCount;
    cmd->state       = state;
}

void DX12BridgeBackend::DrawIndexed(PrimitiveType prim, BufferHandle vb, BufferHandle ib, int32_t baseVertex, uint32_t startIndex, uint32_t primCount, const FFPState& state) {
    if (primCount == 0 || m_hostBroken) return;
    auto* cmd = reinterpret_cast<ipc::BridgeDrawIndexedCmd*>(
        BeginAppendCommand(ipc::BridgeCmdType::DrawIndexed, sizeof(ipc::BridgeDrawIndexedCmd)));
    if (!cmd) return;
    cmd->prim       = static_cast<uint32_t>(prim);
    cmd->vb         = vb;
    cmd->ib         = ib;
    cmd->baseVertex = baseVertex;
    cmd->startIndex = startIndex;
    cmd->primCount  = primCount;
    cmd->state      = state;
}

void DX12BridgeBackend::DrawUser(PrimitiveType prim, const void* vdata, uint32_t vcount, uint32_t stride, const void* idata, uint32_t icount, bool index32, const FFPState& state) {
    if (!vdata || vcount == 0 || stride == 0 || m_hostBroken) return;
    const uint32_t vbBytes = vcount * stride;
    const uint32_t idxBytes = (idata && icount > 0) ? (icount * (index32 ? 4u : 2u)) : 0u;
    const uint32_t totalPayload = static_cast<uint32_t>(sizeof(ipc::BridgeDrawUserCmd)) + vbBytes + idxBytes;
    uint8_t* mem = BeginAppendCommand(ipc::BridgeCmdType::DrawUser, totalPayload);
    if (!mem) return;

    auto* cmd = reinterpret_cast<ipc::BridgeDrawUserCmd*>(mem);
    cmd->prim       = static_cast<uint32_t>(prim);
    cmd->vcount     = vcount;
    cmd->stride     = stride;
    cmd->icount     = icount;
    cmd->hasIndices = (idata && icount > 0) ? 1 : 0;
    cmd->index32    = index32 ? 1 : 0;
    cmd->pad[0]     = cmd->pad[1] = 0;
    cmd->state      = state;
    std::memcpy(mem + sizeof(*cmd), vdata, vbBytes);
    if (idxBytes > 0) {
        std::memcpy(mem + sizeof(*cmd) + vbBytes, idata, idxBytes);
    }
}

void DX12BridgeBackend::EndFrameAndPresent(const std::function<void()>& overlayCallback) {
    if (!m_hostBroken) {
        BeginAppendCommand(ipc::BridgeCmdType::EndFrame, 0);
        if (!FlushToHost(false)) {
            return;
        }
    }

    if (m_hdr && m_hdr->sharedTargetGeneration != m_openSharedGen && m_hdr->sharedTexHandleInClient != 0) {
        WaitForGpu();
        ReopenSharedTextureFromHeader();
    }

    if (m_hdr) {
        m_stats = ipc::FromBridgeStats(m_hdr->stats);
        m_stats.borderless = !m_windowed;
    }

    auto& fc = m_frames[m_frameIdx];
    WaitForFenceValue(fc.fenceValue);
    fc.cmdAlloc->Reset();
    m_cmdList->Reset(fc.cmdAlloc.Get(), nullptr);

    const uint32_t bbIdx = m_swapChain->GetCurrentBackBufferIndex();
    ID3D12Resource* backBuffer = m_backBuffers[bbIdx].Get();
    const D3D12_CPU_DESCRIPTOR_HANDLE bbRtv = GetRtvCpu(bbIdx);

    D3D12_RESOURCE_STATES sharedState = D3D12_RESOURCE_STATE_COMMON;
    if (m_sharedTex) {
        TransitionBarrier(m_cmdList.Get(), backBuffer, m_backBufferStates[bbIdx], D3D12_RESOURCE_STATE_COPY_DEST);
        TransitionBarrier(m_cmdList.Get(), m_sharedTex.Get(), sharedState, D3D12_RESOURCE_STATE_COPY_SOURCE);
        m_cmdList->CopyResource(backBuffer, m_sharedTex.Get());
        TransitionBarrier(m_cmdList.Get(), m_sharedTex.Get(), sharedState, D3D12_RESOURCE_STATE_COMMON);
    }

    if (overlayCallback) {
        TransitionBarrier(m_cmdList.Get(), backBuffer, m_backBufferStates[bbIdx], D3D12_RESOURCE_STATE_RENDER_TARGET);
        m_cmdList->OMSetRenderTargets(1, &bbRtv, FALSE, nullptr);
        D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f};
        D3D12_RECT rc{0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height)};
        m_cmdList->RSSetViewports(1, &vp);
        m_cmdList->RSSetScissorRects(1, &rc);
        ID3D12DescriptorHeap* heaps[1] = { m_imguiSrvHeap.Get() };
        m_cmdList->SetDescriptorHeaps(1, heaps);
        overlayCallback();
    }

    TransitionBarrier(m_cmdList.Get(), backBuffer, m_backBufferStates[bbIdx], D3D12_RESOURCE_STATE_PRESENT);
    m_cmdList->Close();

    if (m_sharedFence && m_hdr && m_hdr->hostSignalFenceValue > 0) {
        m_cmdQueue->Wait(m_sharedFence.Get(), m_hdr->hostSignalFenceValue);
    }

    ID3D12CommandList* lists[] = { m_cmdList.Get() };
    m_cmdQueue->ExecuteCommandLists(1, lists);

    if (m_sharedFence && m_hdr && m_hdr->hostSignalFenceValue > 0) {
        const uint64_t clientDone = m_hdr->hostSignalFenceValue + 1;
        m_cmdQueue->Signal(m_sharedFence.Get(), clientDone);
        m_hdr->clientDoneFenceValue = clientDone;
    }

    UINT syncInterval = m_overrides.vsync ? 1u : 0u;
    UINT presentFlags = (!m_overrides.vsync && m_allowTearing) ? DXGI_PRESENT_ALLOW_TEARING : 0u;
    m_swapChain->Present(syncInterval, presentFlags);

    fc.fenceValue = ++m_fenceValue;
    m_cmdQueue->Signal(m_fence.Get(), m_fenceValue);
    m_frameIdx = (m_frameIdx + 1) % kFrameCount;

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
}

FrameStats DX12BridgeBackend::GetStats() const {
    return m_stats;
}

std::vector<TextureInfoEntry> DX12BridgeBackend::GetTextureList() const {
    std::lock_guard<std::mutex> lock(m_texMutex);
    std::vector<TextureInfoEntry> list;
    list.reserve(m_texMeta.size());
    for (const auto& [h, meta] : m_texMeta) {
        list.push_back({h, meta.desc.width, meta.desc.height, meta.desc.mipLevels, meta.desc.format, meta.desc.debugName});
    }
    std::sort(list.begin(), list.end(), [](const TextureInfoEntry& a, const TextureInfoEntry& b) {
        return a.handle < b.handle;
    });
    return list;
}

bool DX12BridgeBackend::InitImGui() {
    if (!m_device || !m_cmdQueue || !m_imguiSrvHeap) return false;
    ImGui_ImplDX12_InitInfo info{};
    info.Device = m_device.Get();
    info.CommandQueue = m_cmdQueue.Get();
    info.NumFramesInFlight = kFrameCount;
    info.RTVFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
    info.DSVFormat = DXGI_FORMAT_UNKNOWN;
    info.SrvDescriptorHeap = m_imguiSrvHeap.Get();
    info.UserData = this;
    info.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo* initInfo,
                                   D3D12_CPU_DESCRIPTOR_HANDLE* outCpu,
                                   D3D12_GPU_DESCRIPTOR_HANDLE* outGpu) {
        auto* self = static_cast<DX12BridgeBackend*>(initInfo->UserData);
        *outCpu = self->m_imguiSrvHeap->GetCPUDescriptorHandleForHeapStart();
        *outGpu = self->m_imguiSrvHeap->GetGPUDescriptorHandleForHeapStart();
    };
    info.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE) {};

    m_imguiInitialized = ImGui_ImplDX12_Init(&info);
    return m_imguiInitialized;
}

void DX12BridgeBackend::ShutdownImGui() {
    if (m_imguiInitialized) {
        WaitForGpu();
        ImGui_ImplDX12_Shutdown();
        m_imguiInitialized = false;
    }
}

void DX12BridgeBackend::BeginImGuiFrame() {
    if (m_imguiInitialized) {
        ImGui_ImplDX12_NewFrame();
    }
}

void DX12BridgeBackend::RenderImGuiDrawData(void* drawData) {
    if (m_imguiInitialized && drawData && m_cmdList) {
        ImGui_ImplDX12_RenderDrawData(static_cast<ImDrawData*>(drawData), m_cmdList.Get());
    }
}

} // namespace sw
