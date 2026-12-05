#pragma once

#include <cstdint>
#include <string>

namespace sw {

struct InputFixStats {
    bool     di8HooksActive = false;
    bool     smoothCursorActive = false;
    uint32_t bufferSize = 0;
    uint64_t overflowsPrevented = 0;
    uint64_t eventsCoalesced = 0;
    uint32_t peakQueueDepth = 0;
    float    cursorUpdateHz = 0.0f;
};

class EngineHooks {
public:
    static bool Install();
    static void EnsureInstalledDeferred();
    static void Uninstall();

    static bool IsInstalled();
    static std::string GetCurrentLoadingTexturePath();
    static bool IsIn3DRenderLayer();
    static uint64_t GetLayerRenderCount();
    static uint32_t GetLayer17FixCount();
    static uint32_t GetLayer17LastRawValue();

    static void SetActiveDisplayState(uint32_t physW, uint32_t physH, bool borderless);
    static void RequestDisplayReapply();
    static void ProcessPendingDisplayReapply(void* hwndPtr);

    static void UpdateSmoothCursor(uint32_t virtW, uint32_t virtH);
    static InputFixStats GetInputFixStats();
};

} // namespace sw
