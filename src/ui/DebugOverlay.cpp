#include "DebugOverlay.h"
#include "../config/Config.h"
#include "../config/Logger.h"
#include "../d3d9/ProxyTexture9.h"
#include "../d3d9/TextureOverride.h"
#include "../hooks/EngineHooks.h"

#include <imgui.h>
#include <imgui_impl_win32.h>
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <cmath>
#include <cstring>

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

namespace sw {

namespace {
DebugOverlay* g_overlayInstance = nullptr;

bool StrContainsCI(const std::string& hay, const char* needle) {
    if (!needle || !needle[0]) return true;
    std::string h = hay, n = needle;
    for (char& c : h) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    for (char& c : n) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return h.find(n) != std::string::npos;
}
} // namespace

bool DebugOverlay::HandleDirectInputMouse(float virtX, float virtY,
                                          bool lmbDown, bool rmbDown, bool mmbDown,
                                          float wheelNotches) {
    DebugOverlay* self = g_overlayInstance;
    if (!self || !self->m_initialized || !self->m_visible || !self->m_backend) {
        if (self) {
            self->m_diMouseDown[0] = self->m_diMouseDown[1] = self->m_diMouseDown[2] = false;
            self->m_diWheelAccum = 0.0f;
            self->m_wantCaptureMouse = false;
        }
        return false;
    }

    const bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    if (!shiftHeld) {
        self->m_diMouseDown[0] = self->m_diMouseDown[1] = self->m_diMouseDown[2] = false;
        self->m_diWheelAccum = 0.0f;
        self->m_wantCaptureMouse = false;
        return false;
    }

    const FrameStats stats = self->m_backend->GetStats();
    const float sx = static_cast<float>(stats.width)  / static_cast<float>(std::max(1u, stats.virtualWidth));
    const float sy = static_cast<float>(stats.height) / static_cast<float>(std::max(1u, stats.virtualHeight));

    self->m_diMouseX = virtX * sx;
    self->m_diMouseY = virtY * sy;
    self->m_diMouseDown[0] = lmbDown;
    self->m_diMouseDown[1] = rmbDown;
    self->m_diMouseDown[2] = mmbDown;
    self->m_diWheelAccum += wheelNotches;
    self->m_hasDirectInputMouse = true;

    return self->m_wantCaptureMouse;
}

void DebugOverlay::UpdateDirectInputMousePos(float virtX, float virtY) {
    DebugOverlay* self = g_overlayInstance;
    if (!self || !self->m_initialized || !self->m_visible || !self->m_backend || !self->m_hasDirectInputMouse) {
        return;
    }
    const FrameStats stats = self->m_backend->GetStats();
    const float sx = static_cast<float>(stats.width)  / static_cast<float>(std::max(1u, stats.virtualWidth));
    const float sy = static_cast<float>(stats.height) / static_cast<float>(std::max(1u, stats.virtualHeight));
    self->m_diMouseX = virtX * sx;
    self->m_diMouseY = virtY * sy;
}

bool DebugOverlay::ShouldSwallowMouseInput() {
    DebugOverlay* self = g_overlayInstance;
    if (!self || !self->m_initialized || !self->m_visible) {
        return false;
    }
    const bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    return shiftHeld && self->m_wantCaptureMouse;
}

LRESULT CALLBACK DebugOverlay::WndProcHook(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    DebugOverlay* self = g_overlayInstance;
    if (!self) {
        return DefWindowProcA(hwnd, msg, wParam, lParam);
    }

    if (msg == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT) {
        SetCursor(nullptr);
        return TRUE;
    }

    if (msg == WM_KEYDOWN && wParam == VK_F11 && ((lParam & 0x40000000) == 0)) {
        self->m_visible = !self->m_visible;
        if (!self->m_visible) {
            self->m_wantCaptureMouse = false;
            self->m_diWheelAccum = 0.0f;
            self->m_diMouseDown[0] = self->m_diMouseDown[1] = self->m_diMouseDown[2] = false;
            if (ImGui::GetCurrentContext()) {
                ImGui::GetIO().MouseDrawCursor = false;
            }
        }
        return 0;
    }

    const bool isMouseMsg = (msg >= WM_MOUSEFIRST && msg <= WM_MOUSELAST);
    if (msg == WM_MOUSEWHEEL && self->m_visible && !self->m_hasDirectInputMouse) {
        const bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
        if (shiftHeld) {
            self->m_win32WheelAccum += static_cast<float>(static_cast<SHORT>(HIWORD(wParam))) / 120.0f;
            if (self->m_wantCaptureMouse) {
                return 0;
            }
        }
    }
    if (self->m_visible && ImGui::GetCurrentContext() && !isMouseMsg) {
        if (ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam)) {
            return TRUE;
        }
        const ImGuiIO& io = ImGui::GetIO();
        const bool isKeyMsg = (msg >= WM_KEYFIRST && msg <= WM_KEYLAST);
        if (isKeyMsg && io.WantCaptureKeyboard) {
            return TRUE;
        }
    }

    return CallWindowProcA(self->m_origWndProc, hwnd, msg, wParam, lParam);
}

bool DebugOverlay::Init(HWND hwnd, IRenderBackend* backend) {
    if (!hwnd || !backend) return false;
    m_hwnd = hwnd;
    m_backend = backend;

    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // keep game dir clean
    ImGui::StyleColorsDark();

    const FrameStats stats = m_backend->GetStats();
    const auto& cfg = Config::Get();
    m_uiScale = (cfg.overlayScale > 0.05f)
        ? std::clamp(cfg.overlayScale, 0.6f, 3.0f)
        : std::clamp((static_cast<float>(stats.height) / 1080.0f) * 0.80f, 0.85f, 2.2f);
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowPadding = ImVec2(7.0f, 6.0f);
    style.FramePadding = ImVec2(5.0f, 3.0f);
    style.ItemSpacing = ImVec2(6.0f, 4.0f);
    style.WindowRounding = 4.0f;
    style.FrameRounding = 3.0f;
    io.FontGlobalScale = m_uiScale;
    style.ScaleAllSizes(m_uiScale);

    if (cfg.uiScale <= 0.05f) {
        m_scalePresetIdx = 0;
    } else if (std::fabs(cfg.uiScale - 1.0f) < 0.1f) {
        m_scalePresetIdx = 1;
    } else if (std::fabs(cfg.uiScale - 1.5f) < 0.1f) {
        m_scalePresetIdx = 2;
    } else if (std::fabs(cfg.uiScale - 2.0f) < 0.1f) {
        m_scalePresetIdx = 3;
    } else if (std::fabs(cfg.uiScale - 2.5f) < 0.1f) {
        m_scalePresetIdx = 4;
    } else {
        m_scalePresetIdx = 5;
    }
    m_savedNotice = false;

    if (!ImGui_ImplWin32_Init(m_hwnd)) {
        SW_LOG_ERROR("ImGui_ImplWin32_Init failed");
        ImGui::DestroyContext();
        return false;
    }
    if (!m_backend->InitImGui()) {
        SW_LOG_ERROR("Backend InitImGui failed");
        ImGui_ImplWin32_Shutdown();
        ImGui::DestroyContext();
        return false;
    }

    g_overlayInstance = this;
    m_origWndProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrA(m_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&WndProcHook)));

    m_initialized = true;
    SW_LOG_INFO("DebugOverlay (Dear ImGui) initialized. Press F11 in-game to toggle.");
    return true;
}

void DebugOverlay::Shutdown() {
    if (!m_initialized) return;
    if (m_hwnd && m_origWndProc) {
        SetWindowLongPtrA(m_hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(m_origWndProc));
        m_origWndProc = nullptr;
    }
    if (g_overlayInstance == this) {
        g_overlayInstance = nullptr;
    }
    if (m_backend) {
        m_backend->ShutdownImGui();
    }
    ImGui_ImplWin32_Shutdown();
    ImGui::DestroyContext();
    m_initialized = false;
}

void DebugOverlay::Render() {
    if (!m_initialized || !m_visible || !m_backend) return;

    m_backend->BeginImGuiFrame();
    ImGui_ImplWin32_NewFrame();

    const FrameStats stats = m_backend->GetStats();
    ImGuiIO& io = ImGui::GetIO();
    if (stats.width > 0 && stats.height > 0) {
        io.DisplaySize = ImVec2(static_cast<float>(stats.width), static_cast<float>(stats.height));
        if (Config::Get().overlayScale <= 0.05f) {
            const float targetScale = std::clamp((static_cast<float>(stats.height) / 1080.0f) * 0.80f, 0.85f, 2.2f);
            if (std::fabs(targetScale - m_uiScale) > 0.05f && m_uiScale > 0.05f) {
                ImGui::GetStyle().ScaleAllSizes(targetScale / m_uiScale);
                m_uiScale = targetScale;
                io.FontGlobalScale = m_uiScale;
            }
        }
    }

    const bool shiftHeld = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    if (shiftHeld && m_hasDirectInputMouse) {
        io.AddMousePosEvent(m_diMouseX, m_diMouseY);
        io.AddMouseButtonEvent(0, m_diMouseDown[0]);
        io.AddMouseButtonEvent(1, m_diMouseDown[1]);
        io.AddMouseButtonEvent(2, m_diMouseDown[2]);
        if (std::fabs(m_diWheelAccum) > 1e-4f) {
            io.AddMouseWheelEvent(0.0f, m_diWheelAccum);
            m_diWheelAccum = 0.0f;
        }
        io.MouseDrawCursor = true;
    } else if (shiftHeld && m_hwnd) {
        POINT pt{};
        GetCursorPos(&pt);
        ScreenToClient(m_hwnd, &pt);
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        const float cw = static_cast<float>(std::max<LONG>(1, rc.right - rc.left));
        const float ch = static_cast<float>(std::max<LONG>(1, rc.bottom - rc.top));
        const float sx = (stats.width > 0) ? (static_cast<float>(stats.width) / cw) : 1.0f;
        const float sy = (stats.height > 0) ? (static_cast<float>(stats.height) / ch) : 1.0f;
        io.AddMousePosEvent(static_cast<float>(pt.x) * sx, static_cast<float>(pt.y) * sy);
        io.AddMouseButtonEvent(0, (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0);
        io.AddMouseButtonEvent(1, (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0);
        io.AddMouseButtonEvent(2, (GetAsyncKeyState(VK_MBUTTON) & 0x8000) != 0);
        if (std::fabs(m_win32WheelAccum) > 1e-4f) {
            io.AddMouseWheelEvent(0.0f, m_win32WheelAccum);
            m_win32WheelAccum = 0.0f;
        }
        io.MouseDrawCursor = true;
    } else {
        io.AddMousePosEvent(-FLT_MAX, -FLT_MAX);
        io.AddMouseButtonEvent(0, false);
        io.AddMouseButtonEvent(1, false);
        io.AddMouseButtonEvent(2, false);
        m_diWheelAccum = 0.0f;
        m_win32WheelAccum = 0.0f;
        io.MouseDrawCursor = false;
    }

    ImGui::NewFrame();
    m_wantCaptureMouse = shiftHeld && io.WantCaptureMouse;

    DebugOverrides& ov = m_backend->GetOverrides();

    ImGui::SetNextWindowSize(ImVec2(360.f * m_uiScale, 400.f * m_uiScale), ImGuiCond_FirstUseEver);
    const ImGuiWindowFlags winFlags = shiftHeld ? ImGuiWindowFlags_None : ImGuiWindowFlags_NoInputs;
    if (ImGui::Begin("Star Wolves DX11 [F11]", &m_visible, winFlags)) {
        if (!m_visible) {
            io.MouseDrawCursor = false;
            m_wantCaptureMouse = false;
        }

        if (shiftHeld) {
            ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.45f, 1.0f), "[SHIFT held - Interactive]");
        } else {
            ImGui::TextDisabled("Hold [SHIFT] to interact (click-through otherwise)");
        }

        const float gameUiScale = static_cast<float>(stats.height) / static_cast<float>(std::max(1u, stats.virtualHeight));
        const uint32_t l17Fixes = EngineHooks::GetLayer17FixCount();
        if (stats.msaaSamples > 1) {
            ImGui::Text("%s | %ux%u (%s, %ux MSAA) | %.1f FPS",
                        m_backend->GetBackendName(), stats.width, stats.height,
                        stats.borderless ? "Borderless" : "Windowed", stats.msaaSamples, stats.fps);
        } else {
            ImGui::Text("%s | %ux%u (%s) | %.1f FPS",
                        m_backend->GetBackendName(), stats.width, stats.height,
                        stats.borderless ? "Borderless" : "Windowed", stats.fps);
        }
        ImGui::Text("UI: %ux%u (%.2fx) | Hooks: %s | L17: %s",
                    stats.virtualWidth, stats.virtualHeight, gameUiScale,
                    EngineHooks::IsInstalled() ? "Active" : "Off",
                    (l17Fixes > 0) ? "Fixed" : "Armed");

        if (ImGui::CollapsingHeader("Display & UI Scaling")) {
            static const char* kBackendLabels[] = { "DX12 (64-bit DXR)", "DX12 (32-bit)", "DX11" };
            static const char* kBackendIds[]    = { "DX12_64", "DX12", "DX11" };
            int backendIdx = 0;
            if (Config::Get().backend == "DX12") backendIdx = 1;
            else if (Config::Get().backend == "DX11") backendIdx = 2;
            if (ImGui::Combo("Backend", &backendIdx, kBackendLabels, IM_ARRAYSIZE(kBackendLabels))) {
                Config::Get().backend = kBackendIds[backendIdx];
                m_backendChangedNotice = true;
                m_savedNotice = false;
            }
            if (m_backendChangedNotice) {
                ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "Restart game after switching backend");
            }
            static const char* kScaleLabels[] = {
                "Auto (1080p ref)", "1.0x (Native)", "1.5x", "2.0x", "2.5x", "3.0x"
            };
            static const float kScaleValues[] = { 0.0f, 1.0f, 1.5f, 2.0f, 2.5f, 3.0f };
            if (ImGui::Combo("UI Scale", &m_scalePresetIdx, kScaleLabels, IM_ARRAYSIZE(kScaleLabels))) {
                Config::Get().uiScale = kScaleValues[m_scalePresetIdx];
                EngineHooks::RequestDisplayReapply();
                m_savedNotice = false;
            }
            static const char* kMsaaLabels[] = { "Off (1x)", "2x MSAA", "4x MSAA", "8x MSAA" };
            static constexpr uint32_t kMsaaValues[] = { 1, 2, 4, 8 };
            int msaaIdx = 0;
            if (ov.msaaSamples >= 8) msaaIdx = 3;
            else if (ov.msaaSamples >= 4) msaaIdx = 2;
            else if (ov.msaaSamples >= 2) msaaIdx = 1;
            if (ImGui::Combo("MSAA", &msaaIdx, kMsaaLabels, IM_ARRAYSIZE(kMsaaLabels))) {
                ov.msaaSamples = kMsaaValues[msaaIdx];
                Config::Get().msaaSamples = ov.msaaSamples;
                m_savedNotice = false;
            }
            if (ImGui::Button("Save Display")) {
                auto& cfg = Config::Get();
                cfg.uiScale = kScaleValues[m_scalePresetIdx];
                cfg.msaaSamples = ov.msaaSamples;
                cfg.SaveDisplaySettings();
                m_savedNotice = true;
            }
            ImGui::SameLine();
            if (ImGui::Button("Reset Auto")) {
                auto& cfg = Config::Get();
                cfg.renderWidth = 0;
                cfg.renderHeight = 0;
                cfg.borderlessWindowed = true;
                cfg.uiScale = 0.0f;
                m_scalePresetIdx = 0;
                cfg.SaveDisplaySettings();
                EngineHooks::RequestDisplayReapply();
                m_savedNotice = true;
            }
            if (m_savedNotice) {
                ImGui::SameLine();
                ImGui::TextUnformatted("Saved!");
            }
        }

        if (ImGui::CollapsingHeader("Input & Mouse Fix")) {
            auto& cfg = Config::Get();
            const InputFixStats inSt = EngineHooks::GetInputFixStats();
            if (inSt.di8HooksActive) {
                ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.55f, 1.0f),
                                   "DI8 Hooks: Active | Buf: %u | Smooth: %.0f Hz",
                                   inSt.bufferSize, inSt.smoothCursorActive ? inSt.cursorUpdateHz : 0.0f);
            } else {
                ImGui::TextDisabled("DI8 Hooks: Waiting for DirectInput8Create");
            }
            ImGui::Text("Overflows Prevented: %llu | Coalesced: %llu | Peak Q: %u",
                        static_cast<unsigned long long>(inSt.overflowsPrevented),
                        static_cast<unsigned long long>(inSt.eventsCoalesced),
                        inSt.peakQueueDepth);
            bool inChanged = false;
            inChanged |= ImGui::Checkbox("Fix Input Buffer Overflow (2048 + Coalesce)", &cfg.fixInputOverflow);
            inChanged |= ImGui::Checkbox("Smooth High-FPS Cursor", &cfg.smoothCursor);
            if (inChanged) {
                m_inputSavedNotice = false;
            }
            if (ImGui::Button("Save Input")) {
                cfg.SaveInputSettings();
                m_inputSavedNotice = true;
            }
            if (m_inputSavedNotice) {
                ImGui::SameLine();
                ImGui::TextUnformatted("Saved!");
            }
        }

        if (ImGui::CollapsingHeader("Ray Tracing (DXR 1.1)")) {
            if (stats.dxrTier >= 2) {
                ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.55f, 1.0f),
                                   "DXR 1.1 Active | BLAS: %u | TLAS: %u | DynLights: %u",
                                   stats.rtBlasCount, stats.rtTlasInstances, stats.rtDynamicLights);
                bool rtChanged = false;
                rtChanged |= ImGui::Checkbox("Enable DXR 1.1 Ray Tracing", &ov.rtEnabled);
                rtChanged |= ImGui::Checkbox("RT Shadows", &ov.rtShadows);
                ImGui::SameLine();
                rtChanged |= ImGui::Checkbox("RT AO", &ov.rtAO);
                rtChanged |= ImGui::Checkbox("RT Reflections", &ov.rtReflections);
                ImGui::SameLine();
                rtChanged |= ImGui::Checkbox("RT Dyn Lights", &ov.rtDynamicLights);

                if (ov.rtShadows) {
                    rtChanged |= ImGui::SliderFloat("RT Shadow Strength", &ov.rtShadowStrength, 0.0f, 1.0f, "%.2f");
                    rtChanged |= ImGui::SliderFloat("RT Shadow Softness", &ov.rtShadowSoftness, 0.0f, 0.10f, "%.3f");
                    rtChanged |= ImGui::SliderInt("RT Shadow Samples", &ov.rtShadowSamples, 1, 4);
                }
                if (ov.rtAO) {
                    rtChanged |= ImGui::SliderFloat("RTAO Strength", &ov.rtAOStrength, 0.0f, 1.0f, "%.2f");
                    rtChanged |= ImGui::SliderFloat("RTAO Radius", &ov.rtAORadius, 1.0f, 100.0f, "%.1f");
                    rtChanged |= ImGui::SliderInt("RTAO Samples", &ov.rtAOSamples, 1, 8);
                }
                if (ov.rtReflections) {
                    rtChanged |= ImGui::SliderFloat("RT Reflection Strength", &ov.rtReflectionStrength, 0.0f, 2.0f, "%.2f");
                }
                if (ov.rtDynamicLights) {
                    rtChanged |= ImGui::SliderFloat("RT Dyn Light Intensity", &ov.rtDynLightStrength, 0.0f, 2.5f, "%.2f");
                }

                static const char* kRtDebugLabels[] = {
                    "Off (Final)", "Shadows Only", "RTAO Only", "RT Reflections Only", "RT Dynamic Lights Only"
                };
                ImGui::Combo("RT Debug View", &ov.rtDebugView, kRtDebugLabels, IM_ARRAYSIZE(kRtDebugLabels));

                if (rtChanged) {
                    m_rtSavedNotice = false;
                }
                if (ImGui::Button("Reset RT")) {
                    ov.rtEnabled            = true;
                    ov.rtShadows            = true;
                    ov.rtAO                 = true;
                    ov.rtReflections        = true;
                    ov.rtDynamicLights      = true;
                    ov.rtShadowSamples      = 2;
                    ov.rtAOSamples          = 2;
                    ov.rtDebugView          = 0;
                    ov.rtShadowStrength     = 0.85f;
                    ov.rtShadowSoftness     = 0.025f;
                    ov.rtAOStrength         = 0.65f;
                    ov.rtAORadius           = 15.0f;
                    ov.rtReflectionStrength = 0.55f;
                    ov.rtDynLightStrength   = 1.00f;
                    m_rtSavedNotice = false;
                }
                ImGui::SameLine();
                if (ImGui::Button("Save RT")) {
                    auto& cfg = Config::Get();
                    cfg.rtEnabled            = ov.rtEnabled;
                    cfg.rtShadows            = ov.rtShadows;
                    cfg.rtAO                 = ov.rtAO;
                    cfg.rtReflections        = ov.rtReflections;
                    cfg.rtDynamicLights      = ov.rtDynamicLights;
                    cfg.rtShadowSamples      = ov.rtShadowSamples;
                    cfg.rtAOSamples          = ov.rtAOSamples;
                    cfg.rtShadowStrength     = ov.rtShadowStrength;
                    cfg.rtShadowSoftness     = ov.rtShadowSoftness;
                    cfg.rtAOStrength         = ov.rtAOStrength;
                    cfg.rtAORadius           = ov.rtAORadius;
                    cfg.rtReflectionStrength = ov.rtReflectionStrength;
                    cfg.rtDynLightStrength   = ov.rtDynLightStrength;
                    cfg.SaveRTSettings();
                    m_rtSavedNotice = true;
                }
                if (m_rtSavedNotice) {
                    ImGui::SameLine();
                    ImGui::TextUnformatted("Saved!");
                }
            } else {
                ImGui::TextDisabled("DXR 1.1 requires 64-bit DX12 Bridge backend (DX12_64)");
            }
        }

        if (ImGui::CollapsingHeader("HDR & Bloom")) {
            bool hdrChanged = false;
            hdrChanged |= ImGui::Checkbox("Enable HDR & Bloom", &ov.hdrBloomEnabled);
            static const char* kToneMapLabels[] = {
                "ACES Filmic", "Reinhard Luminance", "Neutral (SDR + Bloom)"
            };
            hdrChanged |= ImGui::Combo("Tone Mapping", &ov.toneMapMode, kToneMapLabels, IM_ARRAYSIZE(kToneMapLabels));
            hdrChanged |= ImGui::SliderFloat("Bloom Intensity", &ov.bloomIntensity, 0.0f, 2.0f, "%.2f");
            hdrChanged |= ImGui::SliderFloat("Bloom Threshold", &ov.bloomThreshold, 0.0f, 3.0f, "%.2f");
            hdrChanged |= ImGui::SliderFloat("Bloom Soft Knee", &ov.bloomKnee, 0.0f, 1.0f, "%.2f");
            hdrChanged |= ImGui::SliderFloat("Additive HDR Boost", &ov.additiveHdrBoost, 1.0f, 6.0f, "%.2fx");
            hdrChanged |= ImGui::SliderFloat("Exposure", &ov.exposure, 0.5f, 2.0f, "%.2f");
            if (hdrChanged) {
                m_hdrSavedNotice = false;
            }
            if (ImGui::Button("Reset HDR")) {
                ov.hdrBloomEnabled = true;
                ov.toneMapMode = 0;
                ov.bloomIntensity = 0.45f;
                ov.bloomThreshold = 0.85f;
                ov.bloomKnee = 0.50f;
                ov.additiveHdrBoost = 2.50f;
                ov.exposure = 1.00f;
                m_hdrSavedNotice = false;
            }
            ImGui::SameLine();
            if (ImGui::Button("Save HDR")) {
                auto& cfg = Config::Get();
                cfg.hdrBloomEnabled  = ov.hdrBloomEnabled;
                cfg.toneMapMode      = ov.toneMapMode;
                cfg.bloomIntensity   = ov.bloomIntensity;
                cfg.bloomThreshold   = ov.bloomThreshold;
                cfg.bloomKnee        = ov.bloomKnee;
                cfg.additiveHdrBoost = ov.additiveHdrBoost;
                cfg.exposure         = ov.exposure;
                cfg.SaveHDRSettings();
                m_hdrSavedNotice = true;
            }
            if (m_hdrSavedNotice) {
                ImGui::SameLine();
                ImGui::TextUnformatted("Saved!");
            }
        }

        if (ImGui::CollapsingHeader("Lighting & Materials")) {
            bool lightChanged = false;
            lightChanged |= ImGui::Checkbox("Per-Pixel Lighting & Remaster Materials", &ov.perPixelLighting);
            lightChanged |= ImGui::SliderFloat("Metallic Specular", &ov.specularStrength, 0.0f, 2.0f, "%.2f");
            lightChanged |= ImGui::SliderFloat("Specular Sharpness", &ov.specularPower, 8.0f, 128.0f, "%.0f");
            lightChanged |= ImGui::SliderFloat("Fresnel Rim-Light", &ov.rimStrength, 0.0f, 1.5f, "%.2f");
            lightChanged |= ImGui::SliderFloat("Rim Falloff", &ov.rimPower, 1.5f, 8.0f, "%.1f");
            lightChanged |= ImGui::SliderFloat("Hull Micro-Bump", &ov.microBumpStrength, 0.0f, 1.5f, "%.2f");
            if (lightChanged) {
                m_lightingSavedNotice = false;
            }
            if (ImGui::Button("Reset Lighting")) {
                ov.perPixelLighting  = true;
                ov.specularStrength  = 0.45f;
                ov.specularPower     = 40.0f;
                ov.rimStrength       = 0.28f;
                ov.rimPower          = 3.50f;
                ov.microBumpStrength = 0.30f;
                m_lightingSavedNotice = false;
            }
            ImGui::SameLine();
            if (ImGui::Button("Save Lighting")) {
                auto& cfg = Config::Get();
                cfg.perPixelLighting  = ov.perPixelLighting;
                cfg.specularStrength  = ov.specularStrength;
                cfg.specularPower     = ov.specularPower;
                cfg.rimStrength       = ov.rimStrength;
                cfg.rimPower          = ov.rimPower;
                cfg.microBumpStrength = ov.microBumpStrength;
                cfg.SaveLightingSettings();
                m_lightingSavedNotice = true;
            }
            if (m_lightingSavedNotice) {
                ImGui::SameLine();
                ImGui::TextUnformatted("Saved!");
            }
        }

        if (ImGui::CollapsingHeader("HD Texture Overrides")) {
            auto& cfg = Config::Get();
            if (!m_texPathInitialized) {
                std::strncpy(m_texOverrideDirBuf, cfg.textureOverrideDir.c_str(), sizeof(m_texOverrideDirBuf) - 1);
                m_texOverrideDirBuf[sizeof(m_texOverrideDirBuf) - 1] = '\0';
                m_texPathInitialized = true;
            }

            const TextureOverrideStats texSt = TextureOverrideManager::Get().GetStats();
            if (texSt.enabled && texSt.dirExists && texSt.indexedFiles > 0) {
                ImGui::TextColored(ImVec4(0.45f, 1.0f, 0.55f, 1.0f),
                                   "Active | %u .dds | Overridden: %u | Hits: %u | Fail: %u",
                                   texSt.indexedFiles, texSt.activeOverrides, texSt.totalHits, texSt.failedLoads);
            } else if (!texSt.enabled) {
                ImGui::TextDisabled("Disabled in [Textures]");
            } else {
                ImGui::TextColored(ImVec4(1.0f, 0.78f, 0.35f, 1.0f),
                                   "Inactive (folder missing or 0 .dds files)");
            }
            if (!texSt.resolvedDir.empty()) {
                ImGui::TextDisabled("Path: %s", texSt.resolvedDir.c_str());
            }

            bool texChanged = false;
            if (ImGui::Checkbox("Enable HD Texture Overrides", &cfg.enableTextureOverrides)) {
                if (cfg.enableTextureOverrides) {
                    cfg.textureOverrideDir = m_texOverrideDirBuf;
                    TextureOverrideManager::Get().ReloadIndex();
                }
                ProxyTexture9::RequestRefreshAllOverrides();
                texChanged = true;
            }
            if (ImGui::Checkbox("Override Interface / Icon Textures", &cfg.overrideInterfaceTextures)) {
                ProxyTexture9::RequestRefreshAllOverrides();
                texChanged = true;
            }
            if (ImGui::InputText("Override Folder", m_texOverrideDirBuf, sizeof(m_texOverrideDirBuf))) {
                texChanged = true;
            }
            if (texChanged) {
                m_texSavedNotice = false;
            }
            if (ImGui::Button("Rescan")) {
                cfg.textureOverrideDir = m_texOverrideDirBuf;
                TextureOverrideManager::Get().ReloadIndex();
                ProxyTexture9::RequestRefreshAllOverrides();
                m_texSavedNotice = false;
            }
            ImGui::SameLine();
            if (ImGui::Button("Save Textures")) {
                cfg.textureOverrideDir = m_texOverrideDirBuf;
                cfg.SaveTextureSettings();
                if (cfg.enableTextureOverrides) {
                    TextureOverrideManager::Get().ReloadIndex();
                }
                ProxyTexture9::RequestRefreshAllOverrides();
                m_texSavedNotice = true;
            }
            if (m_texSavedNotice) {
                ImGui::SameLine();
                ImGui::TextUnformatted("Saved!");
            }
        }

        if (ImGui::CollapsingHeader("Render & Pass Debug")) {
            ImGui::Text("3D Pass: %u draws | %u tris", stats.drawCalls3D, stats.triangles3D);
            ImGui::Text("UI Pass: %u draws | %u tris | Tex: %u",
                        stats.drawCallsUI, stats.trianglesUI, stats.activeTextureCount);
            ImGui::Checkbox("Show 3D", &ov.show3D);
            ImGui::SameLine();
            ImGui::Checkbox("Show UI", &ov.showUI);
            ImGui::Checkbox("Wireframe", &ov.wireframe);
            ImGui::SameLine();
            ImGui::Checkbox("VSync", &ov.vsync);
            ImGui::Checkbox("No Light", &ov.disableLighting);
            ImGui::SameLine();
            ImGui::Checkbox("No Fog", &ov.disableFog);
            ImGui::Checkbox("No AlphaTest", &ov.disableAlphaTest);

            int aniso = static_cast<int>(ov.forceAnisotropy);
            if (ImGui::SliderInt("Anisotropy", &aniso, 1, 16)) {
                ov.forceAnisotropy = static_cast<uint32_t>(aniso);
            }
        }

        if (ImGui::CollapsingHeader("Texture Inspector")) {
            ImGui::InputText("Filter", m_texFilter, sizeof(m_texFilter));
            auto texList = m_backend->GetTextureList();
            if (ImGui::BeginTable("TexTable", 4, ImGuiTableFlags_Borders | ImGuiTableFlags_RowBg | ImGuiTableFlags_ScrollY, ImVec2(0, 140.f * m_uiScale))) {
                ImGui::TableSetupColumn("ID", ImGuiTableColumnFlags_WidthFixed, 36.f * m_uiScale);
                ImGui::TableSetupColumn("Size", ImGuiTableColumnFlags_WidthFixed, 78.f * m_uiScale);
                ImGui::TableSetupColumn("Mips", ImGuiTableColumnFlags_WidthFixed, 36.f * m_uiScale);
                ImGui::TableSetupColumn("VFS Path");
                ImGui::TableHeadersRow();
                for (const auto& t : texList) {
                    if (!StrContainsCI(t.debugName, m_texFilter)) continue;
                    ImGui::TableNextRow();
                    ImGui::TableSetColumnIndex(0); ImGui::Text("%u", t.handle);
                    ImGui::TableSetColumnIndex(1); ImGui::Text("%ux%u", t.width, t.height);
                    ImGui::TableSetColumnIndex(2); ImGui::Text("%u", t.mipLevels);
                    ImGui::TableSetColumnIndex(3); ImGui::TextUnformatted(t.debugName.empty() ? "<unnamed>" : t.debugName.c_str());
                }
                ImGui::EndTable();
            }
        }

        if (ImGui::CollapsingHeader("Recent Logs")) {
            auto lines = Logger::GetRecentLines();
            if (ImGui::BeginChild("LogScroll", ImVec2(0, 140.f * m_uiScale), true)) {
                for (const auto& l : lines) {
                    ImGui::TextUnformatted(l.c_str());
                }
                if (ImGui::GetScrollY() >= ImGui::GetScrollMaxY()) {
                    ImGui::SetScrollHereY(1.0f);
                }
            }
            ImGui::EndChild();
        }
    }
    ImGui::End();

    m_wantCaptureMouse = m_visible && shiftHeld && (io.WantCaptureMouse || ImGui::IsAnyItemActive());

    ImGui::Render();
    m_backend->RenderImGuiDrawData(ImGui::GetDrawData());
}

} // namespace sw
