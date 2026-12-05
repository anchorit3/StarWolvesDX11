#pragma once

#include "../rhi/IRenderBackend.h"
#include <Windows.h>

namespace sw {

class DebugOverlay {
public:
    bool Init(HWND hwnd, IRenderBackend* backend);
    void Shutdown();
    void Render();

    bool IsVisible() const { return m_visible; }

    // Called from Input::Poll(1) hook on the game thread.
    // Returns true if the overlay consumed mouse clicks/wheel (Shift held & WantCaptureMouse)
    // so the caller should zero out mouse buttons/wheel seen by the game.
    static bool HandleDirectInputMouse(float virtX, float virtY,
                                       bool lmbDown, bool rmbDown, bool mmbDown,
                                       float wheelNotches);
    static void UpdateDirectInputMousePos(float virtX, float virtY);
    static bool ShouldSwallowMouseInput();

private:
    static LRESULT CALLBACK WndProcHook(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

    HWND m_hwnd = nullptr;
    WNDPROC m_origWndProc = nullptr;
    IRenderBackend* m_backend = nullptr;
    bool m_initialized = false;
    bool m_visible = false;
    bool m_showTextures = false;
    bool m_showLogs = false;
    float m_uiScale = 1.0f;
    int m_scalePresetIdx = 0;
    bool m_savedNotice = false;
    bool m_backendChangedNotice = false;
    bool m_inputSavedNotice = false;
    bool m_hdrSavedNotice = false;
    bool m_lightingSavedNotice = false;
    bool m_rtSavedNotice = false;
    bool m_texSavedNotice = false;
    bool m_texPathInitialized = false;
    float m_diMouseX = 0.0f;
    float m_diMouseY = 0.0f;
    bool m_diMouseDown[3] = {false, false, false};
    float m_diWheelAccum = 0.0f;
    float m_win32WheelAccum = 0.0f;
    bool m_hasDirectInputMouse = false;
    bool m_wantCaptureMouse = false;
    char m_texFilter[128] = {};
    char m_texOverrideDirBuf[260] = {};
};

} // namespace sw
