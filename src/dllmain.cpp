#include "config/Config.h"
#include "config/Logger.h"
#include "d3d9/ProxyD3D9.h"
#include "hooks/EngineHooks.h"

#include <Windows.h>
#include <d3d9.h>

namespace {

void EnableDpiAwareness() {
    HMODULE user32 = GetModuleHandleA("user32.dll");
    if (user32) {
        using FnSetProcessDpiAwarenessContext = BOOL(WINAPI*)(HANDLE);
        auto fn = reinterpret_cast<FnSetProcessDpiAwarenessContext>(
            GetProcAddress(user32, "SetProcessDpiAwarenessContext"));
        if (fn && fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4)))) {
            return;
        }
    }
    SetProcessDPIAware();
}

} // namespace

BOOL APIENTRY DllMain(HMODULE hModule, DWORD ul_reason_for_call, LPVOID) {
    if (ul_reason_for_call == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hModule);
        EnableDpiAwareness();

        auto& cfg = sw::Config::Get();
        cfg.LoadFromDllModule(hModule);

        std::string logPath = cfg.ResolvePath("sw_dx11.log");
        sw::Logger::Init(logPath, static_cast<sw::LogLevel>(cfg.logLevel));
        SW_LOG_INFO("=== Star Wolves DX11 Renderer Starting ===");
        SW_LOG_INFO("DLL Dir: %s", cfg.dllDirectory.c_str());
        SW_LOG_INFO("Config: Backend=%s Borderless=%d Render=%ux%u UIScale=%.2f OverlayScale=%.2f VSync=%d Hooks=%d Overlay=%d Aniso=%u MSAA=%ux",
                    cfg.backend.c_str(),
                    cfg.borderlessWindowed ? 1 : 0,
                    cfg.renderWidth, cfg.renderHeight,
                    cfg.uiScale, cfg.overlayScale,
                    cfg.vsync ? 1 : 0,
                    cfg.enableHooks ? 1 : 0, cfg.enableOverlay ? 1 : 0, cfg.forceAnisotropy, cfg.msaaSamples);

        if (cfg.enableHooks) {
            sw::EngineHooks::Install();
        }
    } else if (ul_reason_for_call == DLL_PROCESS_DETACH) {
        sw::EngineHooks::Uninstall();
        SW_LOG_INFO("=== Star Wolves DX11 Renderer Shutdown ===");
        sw::Logger::Shutdown();
    }
    return TRUE;
}

extern "C" {

IDirect3D9* WINAPI Direct3DCreate9(UINT SDKVersion) {
    SW_LOG_INFO("Direct3DCreate9(SDKVersion=0x%08X)", SDKVersion);
    if (sw::Config::Get().enableHooks) {
        sw::EngineHooks::EnsureInstalledDeferred();
    }
    return new sw::ProxyD3D9();
}

HRESULT WINAPI Direct3DCreate9Ex(UINT SDKVersion, IDirect3D9Ex**) {
    SW_LOG_INFO("Direct3DCreate9Ex(SDKVersion=0x%08X) - returning E_NOTIMPL", SDKVersion);
    return E_NOTIMPL;
}

int WINAPI D3DPERF_BeginEvent(D3DCOLOR, LPCWSTR) { return 0; }
int WINAPI D3DPERF_EndEvent() { return 0; }
DWORD WINAPI D3DPERF_GetStatus() { return 0; }
BOOL WINAPI D3DPERF_QueryRepeatFrame() { return FALSE; }
void WINAPI D3DPERF_SetMarker(D3DCOLOR, LPCWSTR) {}
void WINAPI D3DPERF_SetOptions(DWORD) {}
void WINAPI D3DPERF_SetRegion(D3DCOLOR, LPCWSTR) {}
void WINAPI DebugSetMute(BOOL) {}

} // extern "C"
