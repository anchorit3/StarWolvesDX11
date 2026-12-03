#include "EngineHooks.h"
#include "../config/Config.h"
#include "../config/Logger.h"
#include "../ui/DebugOverlay.h"

#include <MinHook.h>
#include <Windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace sw {

namespace {

constexpr DWORD kExpectedTimeDateStamp = 0x430EFB16;
constexpr DWORD kExpectedSizeOfImage   = 0x00312000;

constexpr uintptr_t kAddrLoadTexture        = 0x0045EFA0;
constexpr uintptr_t kAddrLoadTextureEx      = 0x0045F100;
constexpr uintptr_t kAddrRenderAllLayers    = 0x00427550;
constexpr uintptr_t kAddrLayer17Ctor        = 0x00428290;
constexpr uintptr_t kAddrSetDeviceCoopLevel = 0x00423260;
constexpr uintptr_t kAddrInputPoll          = 0x00423EF0;
constexpr uintptr_t kAddrChangeResolution   = 0x00406AD0;
constexpr uintptr_t kAddrResFilterPatch     = 0x00508417;
constexpr uintptr_t kAddrOptionsWindowInit  = 0x00507960;
constexpr uintptr_t kAddrGuiFindControl     = 0x004669A0;
constexpr uintptr_t kAddrGlobalRootPtr      = 0x006DA200;

using FnLoadTexture        = void*    (__thiscall*)(void* thisPtr, const char* path);
using FnLoadTextureEx      = void*    (__thiscall*)(void* thisPtr, const char* path, void* params);
using FnRenderAllLayers    = void     (__thiscall*)(void* thisPtr, uint32_t param1);
using FnLayer17Ctor        = void*    (__thiscall*)(void* thisPtr, void* sceneMgr);
using FnSetDeviceCoopLevel = int      (__thiscall*)(void* thisPtr, int deviceId, uint32_t flags);
using FnInputPoll          = uint32_t (__thiscall*)(void* thisPtr, int deviceId, float dt);
using FnChangeResolution   = uint32_t (__thiscall*)(void* thisPtr, uint32_t fullscreen, uint32_t width, uint32_t height, uint32_t bpp);
using FnOptionsWindowInit  = uint32_t (__thiscall*)(void* thisPtr);
using FnGuiFindControl     = void*    (__thiscall*)(void* parent, const char* name, int recursive);

FnLoadTexture        g_origLoadTexture = nullptr;
FnLoadTextureEx      g_origLoadTextureEx = nullptr;
FnRenderAllLayers    g_origRenderAllLayers = nullptr;
FnLayer17Ctor        g_origLayer17Ctor = nullptr;
FnSetDeviceCoopLevel g_origSetDeviceCoopLevel = nullptr;
FnInputPoll          g_origInputPoll = nullptr;
FnChangeResolution   g_origChangeResolution = nullptr;
FnOptionsWindowInit  g_origOptionsWindowInit = nullptr;

bool g_installed = false;
uint8_t g_origResFilterBytes[5] = {};
bool g_resFilterPatched = false;
thread_local std::string g_loadingTexPath;
thread_local bool g_in3DLayer = false;
std::atomic<uint64_t> g_layerRenderCount{0};
std::atomic<uint32_t> g_layer17FixCount{0};
std::atomic<uint32_t> g_layer17LastRawVal{0};
std::atomic<uint32_t> g_activePhysW{0};
std::atomic<uint32_t> g_activePhysH{0};
std::atomic<uint32_t> g_activeBorderless{1};
std::atomic<bool>     g_pendingDisplayReapply{false};

struct ScopedTexPath {
    std::string prev;
    explicit ScopedTexPath(const char* path) : prev(std::move(g_loadingTexPath)) {
        g_loadingTexPath = path ? path : "";
    }
    ~ScopedTexPath() {
        g_loadingTexPath = std::move(prev);
    }
};

void* __fastcall Hook_LoadTexture(void* ecx, void*, const char* path) {
    ScopedTexPath guard(path);
    return g_origLoadTexture(ecx, path);
}

void* __fastcall Hook_LoadTextureEx(void* ecx, void*, const char* path, void* params) {
    ScopedTexPath guard(path);
    return g_origLoadTextureEx(ecx, path, params);
}

void __fastcall Hook_RenderAllLayers(void* ecx, void*, uint32_t param1) {
    g_in3DLayer = true;
    g_layerRenderCount.fetch_add(1, std::memory_order_relaxed);
    g_origRenderAllLayers(ecx, param1);
    g_in3DLayer = false;
}

void* __fastcall Hook_Layer17Ctor(void* ecx, void*, void* sceneMgr) {
    void* result = g_origLayer17Ctor(ecx, sceneMgr);
    if (result) {
        auto* updateFlag = reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(result) + 0x1C);
        const uint32_t rawVal = *updateFlag;
        *updateFlag = 1;
        g_layer17LastRawVal.store(rawVal, std::memory_order_relaxed);
        g_layer17FixCount.fetch_add(1, std::memory_order_relaxed);
        SW_LOG_INFO("Fixed StarWolves.exe Layer 0x17 uninitialized m_bUpdate @ %p+0x1C (was 0x%08X -> 1)",
                    result, rawVal);
    }
    return result;
}

int __fastcall Hook_SetDeviceCoopLevel(void* ecx, void*, int deviceId, uint32_t flags) {
    const uint32_t origFlags = flags;
    if (Config::Get().borderlessWindowed && (flags & 0x1u)) {
        flags = (flags & ~0x1u) | 0x2u; // DISCL_EXCLUSIVE -> DISCL_NONEXCLUSIVE
        SW_LOG_INFO("DirectInput8 device %d coop level adjusted 0x%X -> 0x%X (Borderless)",
                    deviceId, origFlags, flags);
    }
    return g_origSetDeviceCoopLevel(ecx, deviceId, flags);
}

uint32_t __fastcall Hook_InputPoll(void* ecx, void*, int deviceId, float dt) {
    uint32_t ret = g_origInputPoll(ecx, deviceId, dt);
    if (deviceId == 1 && ecx) {
        auto* base = reinterpret_cast<uint8_t*>(ecx);
        const float virtX = *reinterpret_cast<const float*>(base + 0x824);
        const float virtY = *reinterpret_cast<const float*>(base + 0x828);
        const float rawWheel = *reinterpret_cast<const float*>(base + 0x834);
        const float wheelSens = *reinterpret_cast<const float*>(base + 0x18);
        const float denom = (wheelSens > 1e-4f) ? (120.0f * wheelSens) : 120.0f;
        const float wheelNotches = rawWheel / denom;

        auto* lmb = reinterpret_cast<int32_t*>(base + 0x854);
        auto* rmb = reinterpret_cast<int32_t*>(base + 0x858);
        auto* mmb = reinterpret_cast<int32_t*>(base + 0x85C);

        const bool swallow = DebugOverlay::HandleDirectInputMouse(
            virtX, virtY, (*lmb < 0), (*rmb < 0), (*mmb < 0), wheelNotches);
        if (swallow) {
            *lmb = 0;
            *rmb = 0;
            *mmb = 0;
            *reinterpret_cast<int32_t*>(base + 0x860) = 0;
            *reinterpret_cast<int32_t*>(base + 0x864) = 0;
            *reinterpret_cast<int32_t*>(base + 0x868) = 0;
            *reinterpret_cast<float*>(base + 0x834) = 0.0f;
        }
    }
    return ret;
}

uint32_t __fastcall Hook_ChangeResolution(void* ecx, void*, uint32_t fullscreen, uint32_t width, uint32_t height, uint32_t bpp) {
    if (width >= 800 && height >= 600) {
        auto& cfg = Config::Get();
        cfg.renderWidth = width;
        cfg.renderHeight = height;
        cfg.borderlessWindowed = (fullscreen != 0);
        cfg.SaveDisplaySettings();
        SW_LOG_INFO("Options ChangeResolution: %ux%u %u-bit fullscreen=%u -> saved to sw_dx11.ini",
                    width, height, bpp, fullscreen);
    }
    return g_origChangeResolution(ecx, fullscreen, width, height, bpp);
}

uint32_t __fastcall Hook_OptionsWindowInit(void* ecx, void*) {
    uint32_t ret = g_origOptionsWindowInit(ecx);
    if (ret != 0 && ecx != nullptr) {
        const uint32_t physW = g_activePhysW.load(std::memory_order_acquire);
        const uint32_t physH = g_activePhysH.load(std::memory_order_acquire);
        const bool borderless = (g_activeBorderless.load(std::memory_order_acquire) != 0);
        if (physW > 0 && physH > 0) {
            auto* base = reinterpret_cast<uint8_t*>(ecx);
            void* rootWnd = *reinterpret_cast<void**>(base + 0x1C);
            const auto* vecBegin = *reinterpret_cast<const uint8_t* const*>(base + 0x30);
            const auto* vecEnd   = *reinterpret_cast<const uint8_t* const*>(base + 0x34);
            const size_t count = (vecBegin && vecEnd > vecBegin)
                ? static_cast<size_t>(vecEnd - vecBegin) / 16u
                : 0u;

            int matchIdx = -1;
            for (size_t i = 0; i < count; ++i) {
                const uint32_t w = *reinterpret_cast<const uint32_t*>(vecBegin + i * 16);
                const uint32_t h = *reinterpret_cast<const uint32_t*>(vecBegin + i * 16 + 4);
                if (w == physW && h == physH) {
                    matchIdx = static_cast<int>(i);
                    break;
                }
            }

            auto fnFindControl = reinterpret_cast<FnGuiFindControl>(kAddrGuiFindControl);
            if (rootWnd && count > 0 && matchIdx >= 0) {
                for (size_t i = 0; i < count; ++i) {
                    char nameBuf[64] = {};
                    std::snprintf(nameBuf, sizeof(nameBuf), "ResListRadioButton%zu", i);
                    void* btn = fnFindControl(rootWnd, nameBuf, 1);
                    if (btn) {
                        *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(btn) + 0x204) =
                            (static_cast<int>(i) == matchIdx) ? 1u : 0u;
                    }
                }
            }

            *reinterpret_cast<uint32_t*>(base + 0x3C) = physW;
            *reinterpret_cast<uint32_t*>(base + 0x40) = physH;
            *reinterpret_cast<uint32_t*>(base + 0x88) = borderless ? 1u : 0u;

            if (rootWnd) {
                void* cb = fnFindControl(rootWnd, "cbFullScreen", 1);
                if (cb) {
                    *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(cb) + 0x204) =
                        borderless ? 1u : 0u;
                }
            }

            SW_LOG_INFO("OptionsWindow::Init synced active mode %ux%u borderless=%d (radio idx=%d/%zu)",
                        physW, physH, borderless ? 1 : 0, matchIdx, count);
        }
    }
    return ret;
}

void PatchResolutionFilter() {
    auto* ptr = reinterpret_cast<uint8_t*>(kAddrResFilterPatch);
    static constexpr uint8_t kExpected[5] = { 0x85, 0xED, 0x7C, 0x09, 0x3B };
    static constexpr uint8_t kJump[5]     = { 0xE9, 0x90, 0x00, 0x00, 0x00 };

    if (std::memcmp(ptr, kExpected, sizeof(kExpected)) != 0) {
        SW_LOG_ERROR("OptionsWindow resolution filter bytes mismatch @ 0x%08X; patch skipped",
                     static_cast<uint32_t>(kAddrResFilterPatch));
        return;
    }

    DWORD oldProt = 0;
    if (VirtualProtect(ptr, sizeof(kJump), PAGE_EXECUTE_READWRITE, &oldProt)) {
        std::memcpy(g_origResFilterBytes, ptr, sizeof(g_origResFilterBytes));
        std::memcpy(ptr, kJump, sizeof(kJump));
        VirtualProtect(ptr, sizeof(kJump), oldProt, &oldProt);
        FlushInstructionCache(GetCurrentProcess(), ptr, sizeof(kJump));
        g_resFilterPatched = true;
        SW_LOG_INFO("Unlocked all 32-bit resolutions in OptionsWindow @ 0x%08X",
                    static_cast<uint32_t>(kAddrResFilterPatch));
    }
}

bool VerifyStarWolvesExePE() {
    HMODULE exeMod = GetModuleHandleA(nullptr);
    if (!exeMod) return false;

    const auto* base = reinterpret_cast<const uint8_t*>(exeMod);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;

    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    const DWORD ts  = nt->FileHeader.TimeDateStamp;
    const DWORD sz  = nt->OptionalHeader.SizeOfImage;
    const uintptr_t imgBase = reinterpret_cast<uintptr_t>(exeMod);

    SW_LOG_INFO("Host PE: Base=0x%08X TimeDateStamp=0x%08X SizeOfImage=0x%08X",
                static_cast<uint32_t>(imgBase), ts, sz);

    if (ts != kExpectedTimeDateStamp || sz != kExpectedSizeOfImage || imgBase != 0x00400000) {
        SW_LOG_ERROR("PE mismatch (expected TS=0x%08X Size=0x%08X Base=0x00400000). Engine hooks disabled.",
                     kExpectedTimeDateStamp, kExpectedSizeOfImage);
        return false;
    }
    return true;
}

} // namespace

bool EngineHooks::Install() {
    if (g_installed) return true;
    if (!VerifyStarWolvesExePE()) {
        return false;
    }

    if (MH_Initialize() != MH_OK) {
        SW_LOG_ERROR("MH_Initialize failed");
        return false;
    }

    auto createAndEnable = [](uintptr_t addr, void* detour, void** orig, const char* name) -> bool {
        MH_STATUS s1 = MH_CreateHook(reinterpret_cast<void*>(addr), detour, orig);
        if (s1 != MH_OK) {
            SW_LOG_ERROR("MH_CreateHook(%s @ 0x%08X) failed (%d)", name, static_cast<uint32_t>(addr), s1);
            return false;
        }
        MH_STATUS s2 = MH_EnableHook(reinterpret_cast<void*>(addr));
        if (s2 != MH_OK) {
            SW_LOG_ERROR("MH_EnableHook(%s @ 0x%08X) failed (%d)", name, static_cast<uint32_t>(addr), s2);
            return false;
        }
        SW_LOG_INFO("Hooked %s @ 0x%08X", name, static_cast<uint32_t>(addr));
        return true;
    };

    bool ok = true;
    ok &= createAndEnable(kAddrLoadTexture,        reinterpret_cast<void*>(&Hook_LoadTexture),        reinterpret_cast<void**>(&g_origLoadTexture),        "LoadTexture");
    ok &= createAndEnable(kAddrLoadTextureEx,      reinterpret_cast<void*>(&Hook_LoadTextureEx),      reinterpret_cast<void**>(&g_origLoadTextureEx),      "LoadTextureEx");
    ok &= createAndEnable(kAddrRenderAllLayers,    reinterpret_cast<void*>(&Hook_RenderAllLayers),    reinterpret_cast<void**>(&g_origRenderAllLayers),    "RenderAllLayers");
    ok &= createAndEnable(kAddrLayer17Ctor,        reinterpret_cast<void*>(&Hook_Layer17Ctor),        reinterpret_cast<void**>(&g_origLayer17Ctor),        "Layer17Ctor");
    ok &= createAndEnable(kAddrSetDeviceCoopLevel, reinterpret_cast<void*>(&Hook_SetDeviceCoopLevel), reinterpret_cast<void**>(&g_origSetDeviceCoopLevel), "SetDeviceCoopLevel");
    ok &= createAndEnable(kAddrInputPoll,          reinterpret_cast<void*>(&Hook_InputPoll),          reinterpret_cast<void**>(&g_origInputPoll),          "InputPoll");
    ok &= createAndEnable(kAddrChangeResolution,   reinterpret_cast<void*>(&Hook_ChangeResolution),   reinterpret_cast<void**>(&g_origChangeResolution),   "ChangeResolution");
    ok &= createAndEnable(kAddrOptionsWindowInit,  reinterpret_cast<void*>(&Hook_OptionsWindowInit),  reinterpret_cast<void**>(&g_origOptionsWindowInit),  "OptionsWindowInit");

    PatchResolutionFilter();

    g_installed = ok;
    if (!ok) {
        SW_LOG_ERROR("One or more engine hooks failed; continuing with partial/no hooks");
    }
    return ok;
}

void EngineHooks::Uninstall() {
    if (!g_installed) return;
    if (g_resFilterPatched) {
        auto* ptr = reinterpret_cast<uint8_t*>(kAddrResFilterPatch);
        DWORD oldProt = 0;
        if (VirtualProtect(ptr, sizeof(g_origResFilterBytes), PAGE_EXECUTE_READWRITE, &oldProt)) {
            std::memcpy(ptr, g_origResFilterBytes, sizeof(g_origResFilterBytes));
            VirtualProtect(ptr, sizeof(g_origResFilterBytes), oldProt, &oldProt);
            FlushInstructionCache(GetCurrentProcess(), ptr, sizeof(g_origResFilterBytes));
        }
        g_resFilterPatched = false;
    }
    MH_DisableHook(MH_ALL_HOOKS);
    MH_Uninitialize();
    g_installed = false;
}

bool EngineHooks::IsInstalled() {
    return g_installed;
}

std::string EngineHooks::GetCurrentLoadingTexturePath() {
    return g_loadingTexPath;
}

bool EngineHooks::IsIn3DRenderLayer() {
    return g_in3DLayer;
}

uint64_t EngineHooks::GetLayerRenderCount() {
    return g_layerRenderCount.load(std::memory_order_relaxed);
}

uint32_t EngineHooks::GetLayer17FixCount() {
    return g_layer17FixCount.load(std::memory_order_relaxed);
}

uint32_t EngineHooks::GetLayer17LastRawValue() {
    return g_layer17LastRawVal.load(std::memory_order_relaxed);
}

void EngineHooks::SetActiveDisplayState(uint32_t physW, uint32_t physH, bool borderless) {
    g_activePhysW.store(physW, std::memory_order_release);
    g_activePhysH.store(physH, std::memory_order_release);
    g_activeBorderless.store(borderless ? 1u : 0u, std::memory_order_release);
}

void EngineHooks::RequestDisplayReapply() {
    g_pendingDisplayReapply.store(true, std::memory_order_release);
}

void EngineHooks::ProcessPendingDisplayReapply(void* hwndPtr) {
    if (!g_pendingDisplayReapply.exchange(false, std::memory_order_acq_rel)) {
        return;
    }

    static bool s_inReapply = false;
    if (s_inReapply) {
        return;
    }
    struct ReapplyGuard {
        bool& flag;
        explicit ReapplyGuard(bool& f) : flag(f) { flag = true; }
        ~ReapplyGuard() { flag = false; }
    } guard(s_inReapply);

    if (!g_installed || !g_origChangeResolution) {
        return;
    }

    const uintptr_t root = *reinterpret_cast<const uintptr_t*>(kAddrGlobalRootPtr);
    if (!root) {
        return;
    }
    void* engine3D = *reinterpret_cast<void* const*>(root + 0x78);
    if (!engine3D) {
        return;
    }

    uint32_t physW = 0, physH = 0;
    uint32_t virtW = 0, virtH = 0;
    bool useBorderless = false;
    Config::ComputeResolutions(hwndPtr, 0, 0, false, physW, physH, virtW, virtH, useBorderless);

    SW_LOG_INFO("Live display reapply: render=%ux%u virtual=%ux%u borderless=%d",
                physW, physH, virtW, virtH, useBorderless ? 1 : 0);
    g_origChangeResolution(engine3D, useBorderless ? 1u : 0u, physW, physH, 32u);
}

} // namespace sw
