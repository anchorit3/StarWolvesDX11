#include "Config.h"

#include <Windows.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace sw {

Config& Config::Get() {
    static Config instance;
    return instance;
}

void Config::LoadFromDllModule(void* hModule) {
    char modPath[MAX_PATH] = {};
    GetModuleFileNameA(static_cast<HMODULE>(hModule), modPath, MAX_PATH);
    std::string full(modPath);
    size_t slash = full.find_last_of("\\/");
    std::string dir = (slash != std::string::npos) ? full.substr(0, slash + 1) : ".\\";
    LoadFromDirectory(dir);
}

void Config::LoadFromDirectory(const std::string& directory) {
    dllDirectory = directory.empty() ? ".\\" : directory;
    if (dllDirectory.back() != '\\' && dllDirectory.back() != '/') {
        dllDirectory.push_back('\\');
    }

    std::string iniPath = dllDirectory + "sw_dx11.ini";

    char backendBuf[32] = {};
    GetPrivateProfileStringA("General", "Backend", "DX12_64", backendBuf, sizeof(backendBuf), iniPath.c_str());
    std::string backendStr = backendBuf;
    for (char& c : backendStr) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    if (backendStr == "DX11") {
        backend = "DX11";
    } else if (backendStr == "DX12") {
        backend = "DX12";
    } else {
        backend = "DX12_64";
    }

    borderlessWindowed = GetPrivateProfileIntA("General", "BorderlessWindowed", 1, iniPath.c_str()) != 0;
    renderWidth        = static_cast<uint32_t>(GetPrivateProfileIntA("General", "RenderWidth", 0, iniPath.c_str()));
    renderHeight       = static_cast<uint32_t>(GetPrivateProfileIntA("General", "RenderHeight", 0, iniPath.c_str()));

    char floatBuf[64] = {};
    GetPrivateProfileStringA("General", "UIScale", "0.0", floatBuf, sizeof(floatBuf), iniPath.c_str());
    uiScale = std::strtof(floatBuf, nullptr);

    GetPrivateProfileStringA("General", "OverlayScale", "0.0", floatBuf, sizeof(floatBuf), iniPath.c_str());
    overlayScale = std::strtof(floatBuf, nullptr);

    vsync              = GetPrivateProfileIntA("General", "VSync", 0, iniPath.c_str()) != 0;
    enableHooks        = GetPrivateProfileIntA("General", "EnableHooks", 1, iniPath.c_str()) != 0;
    enableOverlay      = GetPrivateProfileIntA("General", "EnableOverlay", 1, iniPath.c_str()) != 0;
    logLevel           = GetPrivateProfileIntA("General", "LogLevel", 1, iniPath.c_str());
    forceAnisotropy    = static_cast<uint32_t>(GetPrivateProfileIntA("General", "ForceAnisotropy", 16, iniPath.c_str()));
    msaaSamples        = static_cast<uint32_t>(GetPrivateProfileIntA("General", "MSAA", 4, iniPath.c_str()));
    if (msaaSamples >= 8) msaaSamples = 8;
    else if (msaaSamples >= 4) msaaSamples = 4;
    else if (msaaSamples >= 2) msaaSamples = 2;
    else msaaSamples = 1;

    char shaderBuf[MAX_PATH] = {};
    GetPrivateProfileStringA("General", "ShaderPath", "shaders\\ffp_uber.hlsl", shaderBuf, MAX_PATH, iniPath.c_str());
    shaderPath = shaderBuf;

    GetPrivateProfileStringA("General", "PostShaderPath", "shaders\\post_hdr_bloom.hlsl", shaderBuf, MAX_PATH, iniPath.c_str());
    postShaderPath = shaderBuf;

    hdrBloomEnabled = GetPrivateProfileIntA("HDR", "EnableHDRBloom", 1, iniPath.c_str()) != 0;
    toneMapMode     = GetPrivateProfileIntA("HDR", "ToneMapMode", 0, iniPath.c_str());

    GetPrivateProfileStringA("HDR", "BloomIntensity", "0.45", floatBuf, sizeof(floatBuf), iniPath.c_str());
    bloomIntensity = std::strtof(floatBuf, nullptr);

    GetPrivateProfileStringA("HDR", "BloomThreshold", "0.85", floatBuf, sizeof(floatBuf), iniPath.c_str());
    bloomThreshold = std::strtof(floatBuf, nullptr);

    GetPrivateProfileStringA("HDR", "BloomKnee", "0.50", floatBuf, sizeof(floatBuf), iniPath.c_str());
    bloomKnee = std::strtof(floatBuf, nullptr);

    GetPrivateProfileStringA("HDR", "AdditiveHDRBoost", "2.50", floatBuf, sizeof(floatBuf), iniPath.c_str());
    additiveHdrBoost = std::strtof(floatBuf, nullptr);

    GetPrivateProfileStringA("HDR", "Exposure", "1.00", floatBuf, sizeof(floatBuf), iniPath.c_str());
    exposure = std::strtof(floatBuf, nullptr);

    perPixelLighting = GetPrivateProfileIntA("Lighting", "PerPixelLighting", 1, iniPath.c_str()) != 0;

    GetPrivateProfileStringA("Lighting", "SpecularStrength", "0.45", floatBuf, sizeof(floatBuf), iniPath.c_str());
    specularStrength = std::strtof(floatBuf, nullptr);

    GetPrivateProfileStringA("Lighting", "SpecularPower", "40.0", floatBuf, sizeof(floatBuf), iniPath.c_str());
    specularPower = std::strtof(floatBuf, nullptr);

    GetPrivateProfileStringA("Lighting", "RimStrength", "0.28", floatBuf, sizeof(floatBuf), iniPath.c_str());
    rimStrength = std::strtof(floatBuf, nullptr);

    GetPrivateProfileStringA("Lighting", "RimPower", "3.50", floatBuf, sizeof(floatBuf), iniPath.c_str());
    rimPower = std::strtof(floatBuf, nullptr);

    GetPrivateProfileStringA("Lighting", "MicroBumpStrength", "0.30", floatBuf, sizeof(floatBuf), iniPath.c_str());
    microBumpStrength = std::strtof(floatBuf, nullptr);

    rtEnabled       = GetPrivateProfileIntA("RayTracing", "EnableRT", 1, iniPath.c_str()) != 0;
    rtShadows       = GetPrivateProfileIntA("RayTracing", "RTShadows", 1, iniPath.c_str()) != 0;
    rtAO            = GetPrivateProfileIntA("RayTracing", "RTAO", 1, iniPath.c_str()) != 0;
    rtReflections   = GetPrivateProfileIntA("RayTracing", "RTReflections", 1, iniPath.c_str()) != 0;
    rtDynamicLights = GetPrivateProfileIntA("RayTracing", "RTDynamicLights", 1, iniPath.c_str()) != 0;
    rtShadowSamples = std::clamp(static_cast<int32_t>(GetPrivateProfileIntA("RayTracing", "RTShadowSamples", 2, iniPath.c_str())), 1, 4);
    rtAOSamples     = std::clamp(static_cast<int32_t>(GetPrivateProfileIntA("RayTracing", "RTAOSamples", 2, iniPath.c_str())), 1, 8);

    GetPrivateProfileStringA("RayTracing", "RTShadowStrength", "0.85", floatBuf, sizeof(floatBuf), iniPath.c_str());
    rtShadowStrength = std::strtof(floatBuf, nullptr);

    GetPrivateProfileStringA("RayTracing", "RTShadowSoftness", "0.025", floatBuf, sizeof(floatBuf), iniPath.c_str());
    rtShadowSoftness = std::strtof(floatBuf, nullptr);

    GetPrivateProfileStringA("RayTracing", "RTAOStrength", "0.65", floatBuf, sizeof(floatBuf), iniPath.c_str());
    rtAOStrength = std::strtof(floatBuf, nullptr);

    GetPrivateProfileStringA("RayTracing", "RTAORadius", "15.0", floatBuf, sizeof(floatBuf), iniPath.c_str());
    rtAORadius = std::strtof(floatBuf, nullptr);

    GetPrivateProfileStringA("RayTracing", "RTReflectionStrength", "0.55", floatBuf, sizeof(floatBuf), iniPath.c_str());
    rtReflectionStrength = std::strtof(floatBuf, nullptr);

    GetPrivateProfileStringA("RayTracing", "RTDynLightStrength", "1.00", floatBuf, sizeof(floatBuf), iniPath.c_str());
    rtDynLightStrength = std::strtof(floatBuf, nullptr);

    enableTextureOverrides    = GetPrivateProfileIntA("Textures", "EnableTextureOverrides", 0, iniPath.c_str()) != 0;
    char texDirBuf[MAX_PATH] = {};
    GetPrivateProfileStringA("Textures", "TextureOverrideDir", "textures_hd", texDirBuf, MAX_PATH, iniPath.c_str());
    textureOverrideDir        = texDirBuf;
    overrideInterfaceTextures = GetPrivateProfileIntA("Textures", "OverrideInterfaceTextures", 1, iniPath.c_str()) != 0;

    fixInputOverflow = GetPrivateProfileIntA("Input", "FixInputOverflow", 1, iniPath.c_str()) != 0;
    smoothCursor     = GetPrivateProfileIntA("Input", "SmoothCursor", 1, iniPath.c_str()) != 0;
}

void Config::SaveHDRSettings() const {
    const std::string iniPath = dllDirectory + "sw_dx11.ini";
    char buf[64] = {};

    WritePrivateProfileStringA("HDR", "EnableHDRBloom", hdrBloomEnabled ? "1" : "0", iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%d", toneMapMode);
    WritePrivateProfileStringA("HDR", "ToneMapMode", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", bloomIntensity);
    WritePrivateProfileStringA("HDR", "BloomIntensity", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", bloomThreshold);
    WritePrivateProfileStringA("HDR", "BloomThreshold", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", bloomKnee);
    WritePrivateProfileStringA("HDR", "BloomKnee", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", additiveHdrBoost);
    WritePrivateProfileStringA("HDR", "AdditiveHDRBoost", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", exposure);
    WritePrivateProfileStringA("HDR", "Exposure", buf, iniPath.c_str());
}

void Config::SaveLightingSettings() const {
    const std::string iniPath = dllDirectory + "sw_dx11.ini";
    char buf[64] = {};

    WritePrivateProfileStringA("Lighting", "PerPixelLighting", perPixelLighting ? "1" : "0", iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", specularStrength);
    WritePrivateProfileStringA("Lighting", "SpecularStrength", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.1f", specularPower);
    WritePrivateProfileStringA("Lighting", "SpecularPower", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", rimStrength);
    WritePrivateProfileStringA("Lighting", "RimStrength", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", rimPower);
    WritePrivateProfileStringA("Lighting", "RimPower", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", microBumpStrength);
    WritePrivateProfileStringA("Lighting", "MicroBumpStrength", buf, iniPath.c_str());
}

void Config::SaveRTSettings() const {
    const std::string iniPath = dllDirectory + "sw_dx11.ini";
    char buf[64] = {};

    WritePrivateProfileStringA("RayTracing", "EnableRT", rtEnabled ? "1" : "0", iniPath.c_str());
    WritePrivateProfileStringA("RayTracing", "RTShadows", rtShadows ? "1" : "0", iniPath.c_str());
    WritePrivateProfileStringA("RayTracing", "RTAO", rtAO ? "1" : "0", iniPath.c_str());
    WritePrivateProfileStringA("RayTracing", "RTReflections", rtReflections ? "1" : "0", iniPath.c_str());
    WritePrivateProfileStringA("RayTracing", "RTDynamicLights", rtDynamicLights ? "1" : "0", iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%d", rtShadowSamples);
    WritePrivateProfileStringA("RayTracing", "RTShadowSamples", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%d", rtAOSamples);
    WritePrivateProfileStringA("RayTracing", "RTAOSamples", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", rtShadowStrength);
    WritePrivateProfileStringA("RayTracing", "RTShadowStrength", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.3f", rtShadowSoftness);
    WritePrivateProfileStringA("RayTracing", "RTShadowSoftness", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", rtAOStrength);
    WritePrivateProfileStringA("RayTracing", "RTAOStrength", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.1f", rtAORadius);
    WritePrivateProfileStringA("RayTracing", "RTAORadius", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", rtReflectionStrength);
    WritePrivateProfileStringA("RayTracing", "RTReflectionStrength", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", rtDynLightStrength);
    WritePrivateProfileStringA("RayTracing", "RTDynLightStrength", buf, iniPath.c_str());
}

void Config::SaveTextureSettings() const {
    const std::string iniPath = dllDirectory + "sw_dx11.ini";
    WritePrivateProfileStringA("Textures", "EnableTextureOverrides", enableTextureOverrides ? "1" : "0", iniPath.c_str());
    WritePrivateProfileStringA("Textures", "TextureOverrideDir", textureOverrideDir.c_str(), iniPath.c_str());
    WritePrivateProfileStringA("Textures", "OverrideInterfaceTextures", overrideInterfaceTextures ? "1" : "0", iniPath.c_str());
}

void Config::SaveInputSettings() const {
    const std::string iniPath = dllDirectory + "sw_dx11.ini";
    WritePrivateProfileStringA("Input", "FixInputOverflow", fixInputOverflow ? "1" : "0", iniPath.c_str());
    WritePrivateProfileStringA("Input", "SmoothCursor", smoothCursor ? "1" : "0", iniPath.c_str());
}

void Config::SaveDisplaySettings() const {
    const std::string iniPath = dllDirectory + "sw_dx11.ini";
    char buf[64] = {};

    WritePrivateProfileStringA("General", "Backend", backend.c_str(), iniPath.c_str());
    WritePrivateProfileStringA("General", "BorderlessWindowed", borderlessWindowed ? "1" : "0", iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%u", renderWidth);
    WritePrivateProfileStringA("General", "RenderWidth", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%u", renderHeight);
    WritePrivateProfileStringA("General", "RenderHeight", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", uiScale);
    WritePrivateProfileStringA("General", "UIScale", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%.2f", overlayScale);
    WritePrivateProfileStringA("General", "OverlayScale", buf, iniPath.c_str());

    std::snprintf(buf, sizeof(buf), "%u", msaaSamples);
    WritePrivateProfileStringA("General", "MSAA", buf, iniPath.c_str());
}

void Config::ComputeResolutions(
    void* hwndPtr,
    uint32_t reqW,
    uint32_t reqH,
    bool reqWindowed,
    uint32_t& outPhysW,
    uint32_t& outPhysH,
    uint32_t& outVirtW,
    uint32_t& outVirtH,
    bool& outBorderless) {
    (void)reqWindowed;
    const Config& cfg = Config::Get();
    HWND hwnd = static_cast<HWND>(hwndPtr);

    uint32_t monW = 0;
    uint32_t monH = 0;
    if (hwnd) {
        HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        if (GetMonitorInfoA(mon, &mi)) {
            monW = static_cast<uint32_t>(mi.rcMonitor.right - mi.rcMonitor.left);
            monH = static_cast<uint32_t>(mi.rcMonitor.bottom - mi.rcMonitor.top);
        }
    }
    if (monW == 0 || monH == 0) {
        monW = static_cast<uint32_t>(GetSystemMetrics(SM_CXSCREEN));
        monH = static_cast<uint32_t>(GetSystemMetrics(SM_CYSCREEN));
    }
    if (monW == 0 || monH == 0) {
        monW = 1920;
        monH = 1080;
    }

    outBorderless = cfg.borderlessWindowed;

    if (cfg.renderWidth > 0 && cfg.renderHeight > 0) {
        outPhysW = cfg.renderWidth;
        outPhysH = cfg.renderHeight;
    } else if (outBorderless) {
        outPhysW = monW;
        outPhysH = monH;
    } else {
        outPhysW = reqW;
        outPhysH = reqH;
        if (outPhysW == 0 || outPhysH == 0) {
            RECT rc{};
            if (hwnd && GetClientRect(hwnd, &rc)) {
                outPhysW = static_cast<uint32_t>(rc.right - rc.left);
                outPhysH = static_cast<uint32_t>(rc.bottom - rc.top);
            }
            if (outPhysW == 0) outPhysW = 1280;
            if (outPhysH == 0) outPhysH = 720;
        }
    }

    const float scale = (cfg.uiScale > 0.05f)
        ? std::clamp(cfg.uiScale, 1.0f, 4.0f)
        : ((outPhysH > 1080) ? (static_cast<float>(outPhysH) / 1080.0f) : 1.0f);

    outVirtW = std::max(800u, static_cast<uint32_t>(std::lround(outPhysW / scale)) & ~1u);
    outVirtH = std::max(600u, static_cast<uint32_t>(std::lround(outPhysH / scale)) & ~1u);
    outVirtW = std::min(outVirtW, outPhysW);
    outVirtH = std::min(outVirtH, outPhysH);
}

std::string Config::ResolvePath(const std::string& relativeOrAbsolute) const {
    if (relativeOrAbsolute.size() >= 2 && relativeOrAbsolute[1] == ':') {
        return relativeOrAbsolute;
    }
    if (!relativeOrAbsolute.empty() && (relativeOrAbsolute[0] == '\\' || relativeOrAbsolute[0] == '/')) {
        return relativeOrAbsolute;
    }
    return dllDirectory + relativeOrAbsolute;
}

} // namespace sw
