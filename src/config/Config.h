#pragma once

#include <cstdint>
#include <string>

namespace sw {

struct Config {
    std::string backend = "DX12_64";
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
    uint32_t msaaSamples = 4;
    std::string shaderPath = "shaders\\ffp_uber.hlsl";
    std::string postShaderPath = "shaders\\post_hdr_bloom.hlsl";

    bool hdrBloomEnabled = true;
    int32_t toneMapMode = 0;
    float bloomIntensity = 0.45f;
    float bloomThreshold = 0.85f;
    float bloomKnee = 0.50f;
    float additiveHdrBoost = 2.50f;
    float exposure = 1.00f;

    bool perPixelLighting = true;
    float specularStrength = 0.45f;
    float specularPower = 40.0f;
    float rimStrength = 0.28f;
    float rimPower = 3.50f;
    float microBumpStrength = 0.30f;

    bool rtEnabled = true;
    bool rtShadows = true;
    bool rtAO = true;
    bool rtReflections = true;
    bool rtDynamicLights = true;
    int32_t rtShadowSamples = 2;
    int32_t rtAOSamples = 2;
    float rtShadowStrength = 0.85f;
    float rtShadowSoftness = 0.025f;
    float rtAOStrength = 0.65f;
    float rtAORadius = 15.0f;
    float rtReflectionStrength = 0.55f;
    float rtDynLightStrength = 1.00f;

    bool enableTextureOverrides = false;
    std::string textureOverrideDir = "textures_hd";
    bool overrideInterfaceTextures = true;

    bool fixInputOverflow = true;
    bool smoothCursor = true;

    std::string dllDirectory;

    static Config& Get();
    void LoadFromDllModule(void* hModule);
    void LoadFromDirectory(const std::string& directory);
    void SaveDisplaySettings() const;
    void SaveHDRSettings() const;
    void SaveLightingSettings() const;
    void SaveRTSettings() const;
    void SaveTextureSettings() const;
    void SaveInputSettings() const;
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
