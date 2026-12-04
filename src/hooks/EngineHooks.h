#pragma once

#include <cstdint>
#include <string>

namespace sw {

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
};

} // namespace sw
