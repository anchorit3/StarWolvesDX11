#pragma once

#include <cstdint>
#include <string>

namespace sw {

struct Config {
    bool borderlessWindowed = true;
    uint32_t renderWidth = 0;
    uint32_t renderHeight = 0;
    float uiScale = 0.0f;      // 0.0 = Auto (physH / 1080.0f when physH > 1080)
    float overlayScale = 0.0f; // 0.0 = Auto
    bool vsync = false;
    bool enableHooks = true;
    bool enableOverlay = true;
    int32_t logLevel = 1;
    uint32_t forceAnisotropy = 16;
    std::string shaderPath = "shaders\\ffp_uber.hlsl";

    std::string dllDirectory;

    static Config& Get();
    void LoadFromDllModule(void* hModule);
    void SaveDisplaySettings() const;
    std::string ResolvePath(const std::string& relativeOrAbsolute) const;

    static void ComputeResolutions(
        void* hwndPtr,
        uint32_t reqW,
        uint32_t reqH,
        bool reqWindowed,
        uint32_t& outPhysW,
        uint32_t& outPhysH,
        uint32_t& outVirtW,
        uint32_t& outVirtH,
        bool& outBorderless);
};

} // namespace sw
