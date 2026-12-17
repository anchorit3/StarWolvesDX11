#include "EngineHooks.h"
#include "../config/Config.h"
#include "../config/Logger.h"
#include "../ui/DebugOverlay.h"

#include <MinHook.h>
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <vector>

namespace sw {

namespace {

constexpr uintptr_t kExpectedImgBase = 0x00400000;
constexpr DWORD     kSw3TimeDateStamp = 0x4B9BC98D;
constexpr DWORD     kSw3SizeOfImage   = 0x0046A000;

struct GameProfile {
    const char* name;
    DWORD       timeDateStamp;
    DWORD       sizeOfImage;
    uintptr_t   addrLoadTexture;
    uintptr_t   addrLoadTextureEx;
    uintptr_t   addrRenderAllLayers;
    uintptr_t   addrRenderAllLayersCallSite;
    uintptr_t   addrLayer17Ctor;
    uintptr_t   addrSetDeviceCoopLevel;
    uintptr_t   addrInputPoll;
    uintptr_t   addrChangeResolution;
    uintptr_t   addrOptionsWindowInit;
    uintptr_t   addrGuiFindControl;
    uintptr_t   addrGlobalRootPtr;
    size_t      rootEngine3DOffset;
    size_t      optRootWndOffset;
    size_t      optResVecOffset;
    size_t      optWidthOffset;
    size_t      optHeightOffset;
    size_t      optFullscreenOffset;
    size_t      guiControlCheckedOffset;
    uintptr_t   addrResFilterPatch;
    size_t      resFilterPatchLen;
    uint8_t     resFilterExpected[8];
    uint8_t     resFilterPatch[8];
};

constexpr GameProfile kGameProfiles[] = {
    {
        "Star Wolves 1",
        0x430EFB16,
        0x00312000,
        0x0045EFA0, // LoadTexture
        0x0045F100, // LoadTextureEx
        0x00427550, // RenderAllLayers
        0,          // RenderAllLayers call site (hook prologue directly via MinHook)
        0x00428290, // Layer17Ctor
        0x00423260, // SetDeviceCoopLevel
        0x00423EF0, // InputPoll
        0x00406AD0, // ChangeResolution
        0x00507960, // OptionsWindowInit
        0x004669A0, // GuiFindControl
        0x006DA200, // g_Root
        0x78,
        0x1C,       // OptionsWindow rootWnd
        0x30,       // OptionsWindow res vector (begin/end)
        0x3C,       // OptionsWindow width
        0x40,       // OptionsWindow height
        0x88,
        0x204,
        0x00508417,
        5,
        { 0x85, 0xED, 0x7C, 0x09, 0x3B, 0x00, 0x00, 0x00 },
        { 0xE9, 0x90, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 }
    },
    {
        "Star Wolves 2",
        0x464AACAD,
        0x003EE000,
        0x00465BB0, // LoadTexture
        0x00465D20, // LoadTextureEx
        0x0042A7D0, // RenderAllLayers
        0x00406ADF, // RenderAllLayers call site (prologue is only 4 bytes before loop target)
        0x0042B610, // Layer17Ctor
        0x00425ED0, // SetDeviceCoopLevel
        0x00426BB0, // InputPoll
        0x004073E0, // ChangeResolution
        0x0055EC00, // OptionsWindowInit
        0x0046DED0, // GuiFindControl
        0x007B0B38, // g_Root
        0x94,
        0x1C,       // OptionsWindow rootWnd
        0x30,       // OptionsWindow res vector (begin/end)
        0x3C,       // OptionsWindow width
        0x40,       // OptionsWindow height
        0x90,
        0x228,
        0x0055F7E3,
        6,
        { 0x81, 0x38, 0x40, 0x06, 0x00, 0x00, 0x00, 0x00 },
        { 0xE9, 0xA8, 0x00, 0x00, 0x00, 0x90, 0x00, 0x00 }
    }
};

const GameProfile* g_activeProfile = nullptr;
GameProfile g_runtimeProfile{};
bool g_deferredSw3Pending = false;
std::atomic<bool> g_deferredAttempted{false};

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
uint8_t g_origResFilterBytes[8] = {};
bool g_resFilterPatched = false;
uint8_t g_origRenderCallBytes[5] = {};
bool g_renderCallPatched = false;
std::atomic<void*> g_diMouseDevice{nullptr};
std::atomic<void*> g_diKeyboardDevice{nullptr};
std::atomic<HWND>  g_diHwnd{nullptr};

constexpr GUID kGuidSysMouse = {
    0x6F1D2B60u, 0xD5A0u, 0x11CFu, { 0xBFu, 0xC7u, 0x44u, 0x45u, 0x53u, 0x54u, 0x00u, 0x00u }
};
constexpr GUID kGuidSysKeyboard = {
    0x6F1D2B61u, 0xD5A0u, 0x11CFu, { 0xBFu, 0xC7u, 0x44u, 0x45u, 0x53u, 0x54u, 0x00u, 0x00u }
};

constexpr HRESULT kDiBufferOverflow    = 0x00000001L;
constexpr DWORD   kDigddPeek           = 0x00000001u;
constexpr DWORD   kDimofsX             = 0u;
constexpr DWORD   kDimofsY             = 4u;
constexpr DWORD   kDimofsZ             = 8u;
constexpr DWORD   kTargetDiBufferSize  = 2048u;
constexpr size_t  kMaxStagingQueueSize = 4096u;

struct DiDeviceObjectData {
    DWORD     dwOfs;
    DWORD     dwData;
    DWORD     dwTimeStamp;
    DWORD     dwSequence;
    uintptr_t uAppData;
};
static_assert(sizeof(DiDeviceObjectData) == 20, "x86 DIDEVICEOBJECTDATA must be 20 bytes");

struct DiPropDword {
    DWORD dwSize;
    DWORD dwHeaderSize;
    DWORD dwObj;
    DWORD dwHow;
    DWORD dwData;
};
static_assert(sizeof(DiPropDword) == 20, "DIPROPDWORD must be 20 bytes");

using FnDirectInput8Create = HRESULT (WINAPI*)(HINSTANCE, DWORD, REFIID, LPVOID*, void*);
using FnDI8CreateDevice    = HRESULT (__stdcall*)(void*, const GUID*, void**, void*);
using FnDIDevSetProp       = HRESULT (__stdcall*)(void*, const void*, const void*);
using FnDIDevGetState      = HRESULT (__stdcall*)(void*, DWORD, void*);
using FnDIDevGetData       = HRESULT (__stdcall*)(void*, DWORD, void*, DWORD*, DWORD);
using FnDIDevSetCoopLevel  = HRESULT (__stdcall*)(void*, HWND, DWORD);

FnDirectInput8Create g_origDI8Create        = nullptr;
FnDI8CreateDevice    g_origDI8CreateDevice  = nullptr;
FnDIDevSetProp       g_origDIDevSetProp     = nullptr;
FnDIDevGetState      g_origDIDevGetState    = nullptr;
FnDIDevGetData       g_origDIDevGetData     = nullptr;
FnDIDevSetCoopLevel  g_origDIDevSetCoop     = nullptr;

uintptr_t g_hookedDI8CreateDevAddr = 0;
uintptr_t g_hookedDIDevSetPropAddr = 0;
uintptr_t g_hookedDIDevStateAddr   = 0;
uintptr_t g_hookedDIDevDataAddr    = 0;
uintptr_t g_hookedDIDevCoopAddr    = 0;
bool      g_di8HooksInstalled      = false;

std::mutex g_inputQueueMutex;
std::deque<DiDeviceObjectData> g_mouseQueue;
std::deque<DiDeviceObjectData> g_kbQueue;

std::atomic<uint32_t> g_diBufferSize{0};
std::atomic<uint64_t> g_inputOverflowsPrevented{0};
std::atomic<uint64_t> g_inputEventsCoalesced{0};
std::atomic<uint32_t> g_inputPeakQueueDepth{0};
std::atomic<uint32_t> g_cursorUpdateHzX10{0};

void* g_inputObj = nullptr;
bool  g_cursorLeadActive = false;
float g_cursorBaseX = 0.0f;
float g_cursorBaseY = 0.0f;
float g_cursorLeadX = 0.0f;
float g_cursorLeadY = 0.0f;

LARGE_INTEGER g_hzWindowStart{};
uint32_t g_hzFrameCount = 0;

void CoalesceMouseQueue(std::deque<DiDeviceObjectData>& queue) {
    const size_t beforeCount = queue.size();
    if (beforeCount <= 1) {
        return;
    }

    std::vector<DiDeviceObjectData> out;
    out.reserve(beforeCount);

    int32_t sumX = 0, sumY = 0, sumZ = 0;
    DWORD lastTs = 0, lastSeq = 0;
    uintptr_t lastAppData = 0;

    auto flushAxes = [&]() {
        if (sumX != 0) {
            out.push_back({ kDimofsX, static_cast<DWORD>(sumX), lastTs, lastSeq, lastAppData });
            sumX = 0;
        }
        if (sumY != 0) {
            out.push_back({ kDimofsY, static_cast<DWORD>(sumY), lastTs, lastSeq, lastAppData });
            sumY = 0;
        }
        if (sumZ != 0) {
            out.push_back({ kDimofsZ, static_cast<DWORD>(sumZ), lastTs, lastSeq, lastAppData });
            sumZ = 0;
        }
    };

    for (const auto& ev : queue) {
        if (ev.dwOfs == kDimofsX || ev.dwOfs == kDimofsY || ev.dwOfs == kDimofsZ) {
            if (ev.dwOfs == kDimofsX) sumX += static_cast<int32_t>(ev.dwData);
            else if (ev.dwOfs == kDimofsY) sumY += static_cast<int32_t>(ev.dwData);
            else sumZ += static_cast<int32_t>(ev.dwData);
            lastTs = ev.dwTimeStamp;
            lastSeq = ev.dwSequence;
            lastAppData = ev.uAppData;
        } else {
            flushAxes();
            out.push_back(ev);
        }
    }
    flushAxes();

    if (out.size() < beforeCount) {
        g_inputEventsCoalesced.fetch_add(static_cast<uint64_t>(beforeCount - out.size()), std::memory_order_relaxed);
    }
    queue.assign(out.begin(), out.end());
}

HRESULT DrainRealDeviceData(void* dev, std::deque<DiDeviceObjectData>& queue, bool isMouse,
                              int32_t* outNewDx, int32_t* outNewDy) {
    if (!dev || !g_origDIDevGetData) {
        return E_POINTER;
    }

    int32_t newDx = 0;
    int32_t newDy = 0;
    DiDeviceObjectData tmpBuf[256];

    for (int iter = 0; iter < 8; ++iter) {
        DWORD count = 256u;
        const HRESULT hr = g_origDIDevGetData(dev, sizeof(DiDeviceObjectData), tmpBuf, &count, 0u);
        if (FAILED(hr)) {
            if (outNewDx) *outNewDx = newDx;
            if (outNewDy) *outNewDy = newDy;
            return hr;
        }
        if (hr == kDiBufferOverflow) {
            g_inputOverflowsPrevented.fetch_add(1, std::memory_order_relaxed);
        }

        for (DWORD i = 0; i < count; ++i) {
            const auto& item = tmpBuf[i];
            if (isMouse) {
                if (item.dwOfs == kDimofsX) newDx += static_cast<int32_t>(item.dwData);
                else if (item.dwOfs == kDimofsY) newDy += static_cast<int32_t>(item.dwData);
            }
            if (queue.size() >= kMaxStagingQueueSize) {
                if (isMouse) {
                    CoalesceMouseQueue(queue);
                }
                if (queue.size() >= kMaxStagingQueueSize) {
                    queue.pop_front();
                }
            }
            queue.push_back(item);
        }

        if (count < 256u && hr != kDiBufferOverflow) {
            break;
        }
    }

    uint32_t prevPeak = g_inputPeakQueueDepth.load(std::memory_order_relaxed);
    const uint32_t curDepth = static_cast<uint32_t>(queue.size());
    while (curDepth > prevPeak &&
           !g_inputPeakQueueDepth.compare_exchange_weak(prevPeak, curDepth, std::memory_order_relaxed)) {
    }

    if (isMouse) {
        CoalesceMouseQueue(queue);
    }

    if (outNewDx) *outNewDx = newDx;
    if (outNewDy) *outNewDy = newDy;
    return S_OK;
}

bool HookVtableSlotOnce(void* comObj, size_t slot, void* detour, void** orig, uintptr_t& trackedAddr, const char* label) {
    if (!comObj) return false;
    void** vtbl = *reinterpret_cast<void***>(comObj);
    if (!vtbl || !vtbl[slot]) return false;
    const uintptr_t targetAddr = reinterpret_cast<uintptr_t>(vtbl[slot]);
    if (trackedAddr == targetAddr) {
        return true;
    }
    if (trackedAddr != 0) {
        return true;
    }
    if (MH_CreateHook(reinterpret_cast<void*>(targetAddr), detour, orig) == MH_OK &&
        MH_EnableHook(reinterpret_cast<void*>(targetAddr)) == MH_OK) {
        trackedAddr = targetAddr;
        SW_LOG_INFO("Hooked COM %s (slot %zu) @ 0x%08X", label, slot, static_cast<uint32_t>(targetAddr));
        return true;
    }
    return false;
}

HRESULT __stdcall Hook_DIDev_SetProperty(void* self, const void* rguidProp, const void* pdiph) {
    if (Config::Get().fixInputOverflow &&
        reinterpret_cast<uintptr_t>(rguidProp) == 1u &&
        pdiph != nullptr) {
        DiPropDword prop{};
        std::memcpy(&prop, pdiph, sizeof(prop));
        if (prop.dwSize == sizeof(DiPropDword) &&
            prop.dwHeaderSize == 16u &&
            prop.dwData > 0u &&
            prop.dwData < kTargetDiBufferSize) {
            const DWORD origSize = prop.dwData;
            prop.dwData = kTargetDiBufferSize;
            const HRESULT hr = g_origDIDevSetProp(self, rguidProp, &prop);
            if (SUCCEEDED(hr)) {
                g_diBufferSize.store(kTargetDiBufferSize, std::memory_order_relaxed);
                SW_LOG_INFO("COM DirectInput8 dev %p DIPROP_BUFFERSIZE bumped %lu -> %lu",
                            self, origSize, kTargetDiBufferSize);
                return hr;
            }
        }
    }
    const HRESULT hr = g_origDIDevSetProp(self, rguidProp, pdiph);
    if (SUCCEEDED(hr) && reinterpret_cast<uintptr_t>(rguidProp) == 1u && pdiph != nullptr) {
        DiPropDword prop{};
        std::memcpy(&prop, pdiph, sizeof(prop));
        if (prop.dwSize == sizeof(DiPropDword) && prop.dwData > 0u) {
            g_diBufferSize.store(static_cast<uint32_t>(prop.dwData), std::memory_order_relaxed);
        }
    }
    return hr;
}

HRESULT __stdcall Hook_DIDev_SetCooperativeLevel(void* self, HWND hwnd, DWORD flags) {
    if (hwnd) {
        g_diHwnd.store(hwnd, std::memory_order_release);
    }
    const DWORD origFlags = flags;
    if (flags & 0x1u) {
        flags = (flags & ~0x1u) | 0x2u; // DISCL_EXCLUSIVE -> DISCL_NONEXCLUSIVE (Borderless & Windowed)
        SW_LOG_INFO("COM DirectInput8 dev %p SetCooperativeLevel adjusted 0x%lX -> 0x%lX (%s)",
                    self, origFlags, flags, Config::Get().borderlessWindowed ? "Borderless" : "Windowed");
    }
    return g_origDIDevSetCoop(self, hwnd, flags);
}

HRESULT __stdcall Hook_DIDev_GetDeviceState(void* self, DWORD cbData, void* lpvData) {
    HRESULT hr = g_origDIDevGetState(self, cbData, lpvData);
    if (SUCCEEDED(hr) && g_origInputPoll == nullptr &&
        self && self == g_diMouseDevice.load(std::memory_order_acquire) &&
        DebugOverlay::ShouldSwallowMouseInput() && lpvData && cbData > 0 && cbData <= 64) {
        std::memset(lpvData, 0, cbData);
    }
    return hr;
}

HRESULT __stdcall Hook_DIDev_GetDeviceData(void* self, DWORD cbObjectData, void* rgdod, DWORD* pdwInOut, DWORD dwFlags) {
    const bool fixEnabled = Config::Get().fixInputOverflow;
    void* mouseDev = g_diMouseDevice.load(std::memory_order_acquire);
    void* kbDev    = g_diKeyboardDevice.load(std::memory_order_acquire);
    const bool isMouse = (self != nullptr && self == mouseDev);
    const bool isKb    = (self != nullptr && self == kbDev);

    if (!fixEnabled || cbObjectData != sizeof(DiDeviceObjectData) || (!isMouse && !isKb)) {
        HRESULT hr = g_origDIDevGetData(self, cbObjectData, rgdod, pdwInOut, dwFlags);
        if (fixEnabled && hr == kDiBufferOverflow) {
            g_inputOverflowsPrevented.fetch_add(1, std::memory_order_relaxed);
            hr = S_OK;
        }
        if (SUCCEEDED(hr) && g_origInputPoll == nullptr && isMouse &&
            DebugOverlay::ShouldSwallowMouseInput() && pdwInOut) {
            *pdwInOut = 0;
            return S_OK;
        }
        return hr;
    }

    std::lock_guard<std::mutex> lock(g_inputQueueMutex);
    auto& queue = isMouse ? g_mouseQueue : g_kbQueue;

    // Flush request (rgdod == nullptr)
    if (rgdod == nullptr) {
        queue.clear();
        HRESULT hr = g_origDIDevGetData(self, cbObjectData, rgdod, pdwInOut, dwFlags);
        if (hr == kDiBufferOverflow) {
            g_inputOverflowsPrevented.fetch_add(1, std::memory_order_relaxed);
            hr = S_OK;
        }
        return hr;
    }

    if (!pdwInOut) {
        return E_POINTER;
    }

    const HRESULT drainHr = DrainRealDeviceData(self, queue, isMouse, nullptr, nullptr);
    if (FAILED(drainHr) && queue.empty()) {
        *pdwInOut = 0;
        return drainHr;
    }

    if (isMouse && g_origInputPoll == nullptr && DebugOverlay::ShouldSwallowMouseInput()) {
        if ((dwFlags & kDigddPeek) == 0) {
            queue.clear();
        }
        *pdwInOut = 0;
        return S_OK;
    }

    const DWORD requested = *pdwInOut;
    const DWORD toCopy = std::min<DWORD>(requested, static_cast<DWORD>(queue.size()));
    auto* dst = reinterpret_cast<DiDeviceObjectData*>(rgdod);
    for (DWORD i = 0; i < toCopy; ++i) {
        dst[i] = queue[i];
    }
    if ((dwFlags & kDigddPeek) == 0 && toCopy > 0) {
        queue.erase(queue.begin(), queue.begin() + toCopy);
    }

    *pdwInOut = toCopy;
    return S_OK;
}

HRESULT __stdcall Hook_DI8_CreateDevice(void* self, const GUID* rguid, void** ppDev, void* unk) {
    HRESULT hr = g_origDI8CreateDevice(self, rguid, ppDev, unk);
    if (SUCCEEDED(hr) && ppDev && *ppDev) {
        if (rguid && std::memcmp(rguid, &kGuidSysMouse, sizeof(GUID)) == 0) {
            g_diMouseDevice.store(*ppDev, std::memory_order_release);
            SW_LOG_INFO("Captured COM DirectInput8 SysMouse device @ %p", *ppDev);
        } else if (rguid && std::memcmp(rguid, &kGuidSysKeyboard, sizeof(GUID)) == 0) {
            g_diKeyboardDevice.store(*ppDev, std::memory_order_release);
            SW_LOG_INFO("Captured COM DirectInput8 SysKeyboard device @ %p", *ppDev);
        }
        HookVtableSlotOnce(*ppDev, 6,  reinterpret_cast<void*>(&Hook_DIDev_SetProperty),         reinterpret_cast<void**>(&g_origDIDevSetProp),  g_hookedDIDevSetPropAddr, "IDirectInputDevice8::SetProperty");
        HookVtableSlotOnce(*ppDev, 9,  reinterpret_cast<void*>(&Hook_DIDev_GetDeviceState),      reinterpret_cast<void**>(&g_origDIDevGetState), g_hookedDIDevStateAddr,   "IDirectInputDevice8::GetDeviceState");
        HookVtableSlotOnce(*ppDev, 10, reinterpret_cast<void*>(&Hook_DIDev_GetDeviceData),       reinterpret_cast<void**>(&g_origDIDevGetData),  g_hookedDIDevDataAddr,    "IDirectInputDevice8::GetDeviceData");
        HookVtableSlotOnce(*ppDev, 13, reinterpret_cast<void*>(&Hook_DIDev_SetCooperativeLevel), reinterpret_cast<void**>(&g_origDIDevSetCoop),  g_hookedDIDevCoopAddr,    "IDirectInputDevice8::SetCooperativeLevel");
    }
    return hr;
}

HRESULT WINAPI Hook_DirectInput8Create(HINSTANCE hinst, DWORD dwVersion, REFIID riidltf, LPVOID* ppvOut, void* punkOuter) {
    HRESULT hr = g_origDI8Create(hinst, dwVersion, riidltf, ppvOut, punkOuter);
    if (SUCCEEDED(hr) && ppvOut && *ppvOut) {
        HookVtableSlotOnce(*ppvOut, 3, reinterpret_cast<void*>(&Hook_DI8_CreateDevice),
                           reinterpret_cast<void**>(&g_origDI8CreateDevice),
                           g_hookedDI8CreateDevAddr, "IDirectInput8::CreateDevice");
    }
    return hr;
}

void InstallDirectInput8Hooks() {
    if (g_di8HooksInstalled) {
        return;
    }
    HMODULE diMod = GetModuleHandleA("dinput8.dll");
    if (!diMod) {
        diMod = LoadLibraryA("dinput8.dll");
    }
    if (!diMod) {
        SW_LOG_ERROR("InstallDirectInput8Hooks: dinput8.dll not loaded");
        return;
    }
    void* pCreate = reinterpret_cast<void*>(GetProcAddress(diMod, "DirectInput8Create"));
    if (!pCreate) {
        SW_LOG_ERROR("InstallDirectInput8Hooks: DirectInput8Create not found");
        return;
    }
    if (MH_CreateHook(pCreate, reinterpret_cast<void*>(&Hook_DirectInput8Create),
                      reinterpret_cast<void**>(&g_origDI8Create)) == MH_OK &&
        MH_EnableHook(pCreate) == MH_OK) {
        g_di8HooksInstalled = true;
        SW_LOG_INFO("Hooked DirectInput8Create @ %p (COM buffer/overflow & coop fallback)", pCreate);
    }
}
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
        const char* profName = g_activeProfile ? g_activeProfile->name : "Star Wolves";
        SW_LOG_INFO("Fixed %s Layer 0x17 uninitialized m_bUpdate @ %p+0x1C (was 0x%08X -> 1)",
                    profName, result, rawVal);
    }
    return result;
}

int __fastcall Hook_SetDeviceCoopLevel(void* ecx, void*, int deviceId, uint32_t flags) {
    const uint32_t origFlags = flags;
    if (flags & 0x1u) {
        flags = (flags & ~0x1u) | 0x2u; // DISCL_EXCLUSIVE -> DISCL_NONEXCLUSIVE (Borderless & Windowed)
        SW_LOG_INFO("DirectInput8 device %d coop level adjusted 0x%X -> 0x%X (%s)",
                    deviceId, origFlags, flags, Config::Get().borderlessWindowed ? "Borderless" : "Windowed");
    }
    return g_origSetDeviceCoopLevel(ecx, deviceId, flags);
}

uint32_t __fastcall Hook_InputPoll(void* ecx, void*, int deviceId, float dt) {
    if (deviceId == 1 && ecx && g_cursorLeadActive && g_inputObj == ecx) {
        auto* base = reinterpret_cast<uint8_t*>(ecx);
        *reinterpret_cast<float*>(base + 0x824) = g_cursorBaseX;
        *reinterpret_cast<float*>(base + 0x828) = g_cursorBaseY;
        g_cursorLeadX = 0.0f;
        g_cursorLeadY = 0.0f;
        g_cursorLeadActive = false;
    }

    uint32_t ret = g_origInputPoll(ecx, deviceId, dt);
    if (deviceId == 1 && ecx) {
        auto* base = reinterpret_cast<uint8_t*>(ecx);
        const float virtX = *reinterpret_cast<const float*>(base + 0x824);
        const float virtY = *reinterpret_cast<const float*>(base + 0x828);
        g_inputObj = ecx;
        g_cursorBaseX = virtX;
        g_cursorBaseY = virtY;
        g_cursorLeadX = 0.0f;
        g_cursorLeadY = 0.0f;
        g_cursorLeadActive = false;

        const float rawWheel = *reinterpret_cast<const float*>(base + 0x834);
        const float wheelSens = *reinterpret_cast<const float*>(base + 0x18);
        const float denom = (wheelSens > 1e-4f) ? (120.0f * wheelSens) : 120.0f;
        const float wheelNotches = rawWheel / denom;

        auto* lmb = reinterpret_cast<int32_t*>(base + 0x854);
        auto* rmb = reinterpret_cast<int32_t*>(base + 0x858);
        auto* mmb = reinterpret_cast<int32_t*>(base + 0x85C);

        const bool swallow = DebugOverlay::HandleDirectInputMouse(
            virtX, virtY, (*lmb < 0), (*rmb < 0), (*mmb < 0), wheelNotches);

        bool swallowOutsideClient = false;
        if (g_activeBorderless.load(std::memory_order_acquire) == 0) {
            HWND hwnd = g_diHwnd.load(std::memory_order_acquire);
            if (hwnd && IsWindow(hwnd)) {
                static bool s_btnStartedInClient = false;
                const bool anyBtnDown = (*lmb < 0) || (*rmb < 0) || (*mmb < 0);
                if (GetForegroundWindow() != hwnd) {
                    s_btnStartedInClient = false;
                    swallowOutsideClient = true;
                } else {
                    POINT pt{};
                    RECT rc{};
                    if (GetCursorPos(&pt) && ScreenToClient(hwnd, &pt) && GetClientRect(hwnd, &rc)) {
                        const bool inClient = (PtInRect(&rc, pt) != FALSE);
                        if (!anyBtnDown) {
                            s_btnStartedInClient = inClient;
                        }
                        if (!inClient && !s_btnStartedInClient) {
                            swallowOutsideClient = true;
                        }
                    }
                }
            }
        }

        if (swallow || swallowOutsideClient) {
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
    if (ret != 0 && ecx != nullptr && g_activeProfile != nullptr) {
        const uint32_t physW = g_activePhysW.load(std::memory_order_acquire);
        const uint32_t physH = g_activePhysH.load(std::memory_order_acquire);
        const bool borderless = (g_activeBorderless.load(std::memory_order_acquire) != 0);
        if (physW > 0 && physH > 0) {
            auto* base = reinterpret_cast<uint8_t*>(ecx);
            void* rootWnd = (g_activeProfile->optRootWndOffset != 0)
                ? *reinterpret_cast<void**>(base + g_activeProfile->optRootWndOffset)
                : nullptr;
            const uint8_t* vecBegin = nullptr;
            const uint8_t* vecEnd   = nullptr;
            size_t count = 0;
            if (g_activeProfile->optResVecOffset != 0) {
                vecBegin = *reinterpret_cast<const uint8_t* const*>(base + g_activeProfile->optResVecOffset);
                vecEnd   = *reinterpret_cast<const uint8_t* const*>(base + g_activeProfile->optResVecOffset + 4);
                if (vecBegin && vecEnd > vecBegin && ((vecEnd - vecBegin) % 16u) == 0) {
                    const size_t n = static_cast<size_t>(vecEnd - vecBegin) / 16u;
                    if (n <= 256u) {
                        count = n;
                    }
                }
            }

            int matchIdx = -1;
            for (size_t i = 0; i < count; ++i) {
                const uint32_t w = *reinterpret_cast<const uint32_t*>(vecBegin + i * 16);
                const uint32_t h = *reinterpret_cast<const uint32_t*>(vecBegin + i * 16 + 4);
                if (w == physW && h == physH) {
                    matchIdx = static_cast<int>(i);
                    break;
                }
            }

            auto fnFindControl = reinterpret_cast<FnGuiFindControl>(g_activeProfile->addrGuiFindControl);
            const size_t checkedOff = g_activeProfile->guiControlCheckedOffset;
            if (fnFindControl && checkedOff != 0 && rootWnd && count > 0 && matchIdx >= 0) {
                for (size_t i = 0; i < count; ++i) {
                    char nameBuf[64] = {};
                    std::snprintf(nameBuf, sizeof(nameBuf), "ResListRadioButton%zu", i);
                    void* btn = fnFindControl(rootWnd, nameBuf, 1);
                    if (btn) {
                        *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(btn) + checkedOff) =
                            (static_cast<int>(i) == matchIdx) ? 1u : 0u;
                    }
                }
            }

            if (g_activeProfile->optWidthOffset != 0) {
                *reinterpret_cast<uint32_t*>(base + g_activeProfile->optWidthOffset) = physW;
            }
            if (g_activeProfile->optHeightOffset != 0) {
                *reinterpret_cast<uint32_t*>(base + g_activeProfile->optHeightOffset) = physH;
            }
            if (g_activeProfile->optFullscreenOffset != 0) {
                *reinterpret_cast<uint32_t*>(base + g_activeProfile->optFullscreenOffset) = borderless ? 1u : 0u;
            }

            if (fnFindControl && checkedOff != 0 && rootWnd) {
                void* cb = fnFindControl(rootWnd, "cbFullScreen", 1);
                if (cb) {
                    *reinterpret_cast<uint32_t*>(reinterpret_cast<uint8_t*>(cb) + checkedOff) =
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
    if (!g_activeProfile || g_activeProfile->resFilterPatchLen == 0) {
        return;
    }
    auto* ptr = reinterpret_cast<uint8_t*>(g_activeProfile->addrResFilterPatch);
    const size_t len = g_activeProfile->resFilterPatchLen;

    if (std::memcmp(ptr, g_activeProfile->resFilterExpected, len) != 0) {
        SW_LOG_ERROR("OptionsWindow resolution filter bytes mismatch @ 0x%08X; patch skipped",
                     static_cast<uint32_t>(g_activeProfile->addrResFilterPatch));
        return;
    }

    DWORD oldProt = 0;
    if (VirtualProtect(ptr, len, PAGE_EXECUTE_READWRITE, &oldProt)) {
        std::memcpy(g_origResFilterBytes, ptr, len);
        std::memcpy(ptr, g_activeProfile->resFilterPatch, len);
        VirtualProtect(ptr, len, oldProt, &oldProt);
        FlushInstructionCache(GetCurrentProcess(), ptr, len);
        g_resFilterPatched = true;
        SW_LOG_INFO("Unlocked all 32-bit resolutions in OptionsWindow @ 0x%08X (%s)",
                    static_cast<uint32_t>(g_activeProfile->addrResFilterPatch), g_activeProfile->name);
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

    if (imgBase == kExpectedImgBase) {
        for (const auto& prof : kGameProfiles) {
            if (ts == prof.timeDateStamp && sz == prof.sizeOfImage) {
                g_activeProfile = &prof;
                SW_LOG_INFO("Matched Host PE profile: %s", prof.name);
                return true;
            }
        }
        if (ts == kSw3TimeDateStamp && sz == kSw3SizeOfImage) {
            g_deferredSw3Pending = true;
            SW_LOG_INFO("Matched Host PE profile: Star Wolves 3: Civil War (deferring hook scan until Direct3DCreate9)");
            return false;
        }
    }

    SW_LOG_ERROR("PE mismatch (unsupported executable; expected SW1/SW2/SW3 @ Base=0x00400000). Engine hooks disabled.");
    return false;
}

const uint8_t* FindBytes(const uint8_t* start, size_t len, const void* pat, size_t patLen) {
    if (!start || !pat || patLen == 0 || len < patLen) return nullptr;
    const auto* p = static_cast<const uint8_t*>(pat);
    for (size_t i = 0; i + patLen <= len; ++i) {
        if (start[i] == p[0] && std::memcmp(start + i, p, patLen) == 0) {
            return start + i;
        }
    }
    return nullptr;
}

uintptr_t FindImm32(const uint8_t* textPtr, size_t textSize, uintptr_t textBase, uint32_t imm32, uintptr_t fromVa = 0) {
    size_t startOff = (fromVa > textBase) ? static_cast<size_t>(fromVa - textBase) : 0;
    if (startOff >= textSize) return 0;
    const uint8_t* hit = FindBytes(textPtr + startOff, textSize - startOff, &imm32, sizeof(imm32));
    return hit ? (textBase + static_cast<uintptr_t>(hit - textPtr)) : 0;
}

bool IsPrologueBoundary(const uint8_t* textPtr, size_t off) {
    if (off == 0) return true;
    const uint8_t prev = textPtr[off - 1];
    if (prev == 0xCC || prev == 0x90 || prev == 0xC3) {
        return true;
    }
    if (off >= 3 && textPtr[off - 3] == 0xC2 && textPtr[off - 1] == 0x00) {
        return true;
    }
    return false;
}

bool HasShortLoopIntoPrologue(const uint8_t* fn, size_t scanLen = 0x50) {
    if (!fn) return false;
    for (size_t i = 5; i + 2 <= scanLen; ++i) {
        const uint8_t op = fn[i];
        if (op == 0xEB || (op >= 0x70 && op <= 0x7F)) {
            const int8_t rel = static_cast<int8_t>(fn[i + 1]);
            const ptrdiff_t target = static_cast<ptrdiff_t>(i) + 2 + rel;
            if (target > 0 && target < 5) {
                return true;
            }
        }
    }
    return false;
}

uintptr_t FindFuncStartSeh(const uint8_t* textPtr, uintptr_t textBase, uintptr_t hitVa, size_t maxBack) {
    if (hitVa <= textBase) return 0;
    const size_t hitOff = static_cast<size_t>(hitVa - textBase);
    const size_t minOff = (hitOff > maxBack) ? (hitOff - maxBack) : 1;
    for (size_t off = hitOff; off >= minOff; --off) {
        if (textPtr[off] == 0x6A && textPtr[off + 1] == 0xFF && textPtr[off + 2] == 0x68) {
            if (off >= 3 && textPtr[off - 3] == 0x55 && textPtr[off - 2] == 0x8B && textPtr[off - 1] == 0xEC &&
                IsPrologueBoundary(textPtr, off - 3)) {
                return textBase + off - 3;
            }
            if (IsPrologueBoundary(textPtr, off)) {
                return textBase + off;
            }
        }
    }
    // Fallback: locate closest SEH `6A FF 68` even without CC/C3 byte boundary (if 16-byte aligned)
    for (size_t off = hitOff; off >= minOff; --off) {
        if (((textBase + off) & 0xFu) == 0 &&
            textPtr[off] == 0x6A && textPtr[off + 1] == 0xFF && textPtr[off + 2] == 0x68) {
            return textBase + off;
        }
    }
    return 0;
}

bool ScanStarWolves3Profile(GameProfile& out) {
    out = {};
    out.name = "Star Wolves 3: Civil War";
    out.timeDateStamp = kSw3TimeDateStamp;
    out.sizeOfImage = kSw3SizeOfImage;

    HMODULE exeMod = GetModuleHandleA(nullptr);
    if (!exeMod) return false;
    const auto* base = reinterpret_cast<const uint8_t*>(exeMod);
    const auto* dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
    const auto* nt = reinterpret_cast<const IMAGE_NT_HEADERS*>(base + dos->e_lfanew);
    const IMAGE_SECTION_HEADER* sec = IMAGE_FIRST_SECTION(nt);
    if (!sec || nt->FileHeader.NumberOfSections == 0) return false;

    const uintptr_t textBase = reinterpret_cast<uintptr_t>(base) + sec[0].VirtualAddress;
    const uint8_t* textPtr = reinterpret_cast<const uint8_t*>(textBase);
    const size_t textSize = sec[0].Misc.VirtualSize ? sec[0].Misc.VirtualSize : sec[0].SizeOfRawData;
    const uintptr_t textEnd = textBase + textSize;

    // 1. LoadTexture & LoadTextureEx via D3D9_TextureFactory error strings in .rdata
    const uintptr_t hitLoadTex = FindImm32(textPtr, textSize, textBase, 0x0071CD50u);
    if (hitLoadTex) {
        out.addrLoadTexture = FindFuncStartSeh(textPtr, textBase, hitLoadTex, 0x300);
    }
    const uintptr_t hitLoadTexEx = FindImm32(textPtr, textSize, textBase, 0x0071CDA0u);
    if (hitLoadTexEx) {
        out.addrLoadTextureEx = FindFuncStartSeh(textPtr, textBase, hitLoadTexEx, 0x300);
    }

    // 2. g_Root pointer via "(g_Root)" assert string check
    for (uintptr_t cur = textBase;;) {
        const uintptr_t hit = FindImm32(textPtr, textSize, textBase, 0x00717548u, cur);
        if (!hit) break;
        const size_t hitOff = static_cast<size_t>(hit - textBase);
        if (hitOff >= 24) {
            for (size_t back = 6; back <= 24; ++back) {
                const uint8_t* p = textPtr + hitOff - back;
                uint32_t candidate = 0;
                if (p[0] == 0x83 && p[1] == 0x3D && p[6] == 0x00) {
                    std::memcpy(&candidate, p + 2, 4);
                } else if (p[0] == 0x39 && (p[1] & 0xC7u) == 0x05u) {
                    std::memcpy(&candidate, p + 2, 4);
                }
                if (candidate >= 0x00790000u && candidate < 0x007D0000u) {
                    out.addrGlobalRootPtr = candidate;
                    break;
                }
            }
        }
        if (out.addrGlobalRootPtr != 0) break;
        cur = hit + 4;
    }

    // 3. Input::SetDeviceCoopLevel & Input::Poll around DEV_MOUSE SetCooperativeLevel
    const uintptr_t mouseCoopHit = FindImm32(textPtr, textSize, textBase, 0x0071866Cu);
    if (mouseCoopHit > textBase + 0x2000) {
        const size_t startOff = static_cast<size_t>(mouseCoopHit - textBase) - 0x2000;
        const size_t endOff = std::min<size_t>(textSize, static_cast<size_t>(mouseCoopHit - textBase) + 0x400);

        auto containsCallVtbl = [](const uint8_t* fn, size_t len, uint8_t slot) -> ptrdiff_t {
            for (size_t k = 0; k + 6 <= len; ++k) {
                const bool loadSlot =
                    (fn[k] == 0x8B && (fn[k + 1] & 0xC0u) == 0x40u && fn[k + 2] == slot);
                const bool callSlot =
                    (fn[k] == 0xFF && (fn[k + 1] == 0x50u || fn[k + 1] == 0x51u || fn[k + 1] == 0x52u) && fn[k + 2] == slot);
                if (loadSlot || callSlot) {
                    return static_cast<ptrdiff_t>(k);
                }
            }
            return -1;
        };

        for (size_t off = startOff; off + 0x60 <= endOff; ++off) {
            if (!IsPrologueBoundary(textPtr, off)) continue;
            const uint8_t b0 = textPtr[off];
            if (b0 != 0x53 && b0 != 0x55 && b0 != 0x56 && b0 != 0x8B) continue;

            const uint8_t* fn = textPtr + off;
            const ptrdiff_t unacqOff = containsCallVtbl(fn, 0x40, 0x20u);
            if (unacqOff < 0) continue;
            const ptrdiff_t coopOff = containsCallVtbl(fn + unacqOff, 0x38, 0x34u);
            if (coopOff <= 0) continue;

            static constexpr uint8_t kRet8[3] = { 0xC2, 0x08, 0x00 };
            if (FindBytes(fn + unacqOff + coopOff, 0x50, kRet8, sizeof(kRet8)) != nullptr &&
                !HasShortLoopIntoPrologue(fn, 0x40)) {
                out.addrSetDeviceCoopLevel = textBase + off;
                break;
            }
        }

        const size_t pollSearchStart = (mouseCoopHit > textBase + 0x800)
            ? (static_cast<size_t>(mouseCoopHit - textBase) - 0x800)
            : 0;
        const size_t pollSearchEnd = std::min<size_t>(textSize, static_cast<size_t>(mouseCoopHit - textBase) + 0x2C00);
        static constexpr uint32_t kOff854 = 0x854u;
        static constexpr uint32_t kOff858 = 0x858u;
        static constexpr uint32_t kOff85C = 0x85Cu;
        for (size_t sOff = pollSearchStart;;) {
            const uint8_t* h854 = FindBytes(textPtr + sOff, pollSearchEnd - sOff, &kOff854, 4);
            if (!h854) break;
            const size_t rem = static_cast<size_t>((textPtr + pollSearchEnd) - h854);
            const size_t chkLen = std::min<size_t>(0x180, rem);
            if (FindBytes(h854, chkLen, &kOff858, 4) && FindBytes(h854, chkLen, &kOff85C, 4)) {
                const size_t hitOff = static_cast<size_t>(h854 - textPtr);
                const size_t minOff = (hitOff > 0x500) ? (hitOff - 0x500) : 1;
                for (size_t o = hitOff; o >= minOff; --o) {
                    if (!IsPrologueBoundary(textPtr, o)) continue;
                    const uint8_t* fn = textPtr + o;
                    // Input::Poll allocates DIDEVICEOBJECTDATA[16] (~0x500..0x7FF stack bytes) near entry
                    for (size_t k = 0; k + 6 <= 28; ++k) {
                        if (fn[k] == 0x81 && fn[k + 1] == 0xEC &&
                            (fn[k + 3] == 0x05 || fn[k + 3] == 0x06 || fn[k + 3] == 0x07) &&
                            fn[k + 4] == 0x00 && fn[k + 5] == 0x00) {
                            if (!HasShortLoopIntoPrologue(fn, 0x40)) {
                                out.addrInputPoll = textBase + o;
                            }
                            break;
                        }
                    }
                    if (out.addrInputPoll != 0) break;
                }
                if (out.addrInputPoll != 0) break;
            }
            sOff = static_cast<size_t>(h854 - textPtr) + 4;
        }
    }

    // 4. Locate RenderAllLayers hint only (used to bound Layer 0x17 scan; never patch in SW3)
    uintptr_t firstLayerMgrHit = 0;
    uintptr_t hintRenderAllLayers = 0;
    for (uintptr_t cur = textBase; cur < textBase + 0x40000;) {
        const uintptr_t hit = FindImm32(textPtr, std::min<size_t>(0x40000, textSize), textBase, 0x007175B8u, cur);
        if (!hit) break;
        if (firstLayerMgrHit == 0) firstLayerMgrHit = hit;
        const size_t hitOff = static_cast<size_t>(hit - textBase);
        const size_t maxScan = std::min<size_t>(0x70, textSize - hitOff);
        for (size_t d = 4; d + 5 <= maxScan; ++d) {
            if (textPtr[hitOff + d] == 0xE8) {
                int32_t rel = 0;
                std::memcpy(&rel, textPtr + hitOff + d + 1, 4);
                const uintptr_t tgt = textBase + hitOff + d + 5 + static_cast<uintptr_t>(static_cast<intptr_t>(rel));
                if (tgt >= textBase && tgt + 0x55 <= textEnd) {
                    const uint8_t* fn = reinterpret_cast<const uint8_t*>(tgt);
                    static constexpr uint8_t kRet4[3] = { 0xC2, 0x04, 0x00 };
                    bool hasCmp18 = false;
                    bool hasVtbl04 = false;
                    for (size_t k = 0; k + 4 <= 0x50; ++k) {
                        if ((fn[k] == 0x83 && (fn[k + 1] & 0xF8u) == 0x78u && fn[k + 2] == 0x18 && fn[k + 3] == 0x00) ||
                            (fn[k] == 0x8B && (fn[k + 1] & 0xC0u) == 0x40u && fn[k + 2] == 0x18)) {
                            hasCmp18 = true;
                        }
                        if ((fn[k] == 0x8B && (fn[k + 1] & 0xC0u) == 0x40u && fn[k + 2] == 0x04) ||
                            (fn[k] == 0xFF && (fn[k + 1] == 0x50u || fn[k + 1] == 0x52u) && fn[k + 2] == 0x04)) {
                            hasVtbl04 = true;
                        }
                    }
                    if (hasCmp18 && hasVtbl04 && FindBytes(fn, 0x55, kRet4, 3) != nullptr) {
                        hintRenderAllLayers = tgt;
                        break;
                    }
                }
            }
        }
        if (hintRenderAllLayers != 0) break;
        cur = hit + 4;
    }

    // 5. Layer 0x17 constructor (`push 17h` ... `call` + sets `[reg+18h]` and `[reg+20h]`)
    {
        static constexpr uint8_t kPush17[2] = { 0x6A, 0x17 };
        const size_t searchStart = (hintRenderAllLayers >= textBase)
            ? static_cast<size_t>(hintRenderAllLayers - textBase)
            : 0;
        const size_t searchLen = (hintRenderAllLayers >= textBase)
            ? std::min<size_t>(0x4000, textSize - searchStart)
            : std::min<size_t>(0x60000, textSize);
        for (size_t off = searchStart;;) {
            const uint8_t* hit = FindBytes(textPtr + off, searchStart + searchLen - off, kPush17, 2);
            if (!hit) break;
            bool hasNearbyCall = false;
            for (size_t c = 2; c <= 12 && (hit + c + 5) <= (textPtr + textSize); ++c) {
                if (hit[c] == 0xE8) {
                    hasNearbyCall = true;
                    break;
                }
            }
            if (hasNearbyCall) {
                const size_t rem = std::min<size_t>(0x70, static_cast<size_t>((textPtr + textSize) - hit));
                bool sets18 = false;
                bool sets20 = false;
                for (size_t k = 0; k + 3 <= rem; ++k) {
                    if ((hit[k] == 0x89 || hit[k] == 0xC7) && (hit[k + 1] & 0xC0u) == 0x40u) {
                        if (hit[k + 2] == 0x18) sets18 = true;
                        if (hit[k + 2] == 0x20) sets20 = true;
                    }
                }
                if (sets18 && sets20) {
                    const uintptr_t ctor = FindFuncStartSeh(textPtr, textBase, textBase + static_cast<uintptr_t>(hit - textPtr), 0x80);
                    if (ctor != 0) {
                        out.addrLayer17Ctor = ctor;
                        break;
                    }
                }
            }
            off = static_cast<size_t>(hit - textPtr) + 2;
        }
    }

    // 6. OptionsWindow::Init, GuiFindControl, offsets & Resolution Filter
    const uintptr_t optErrHit = FindImm32(textPtr, textSize, textBase, 0x0072C190u);
    if (optErrHit) {
        out.addrOptionsWindowInit = FindFuncStartSeh(textPtr, textBase, optErrHit, 0x600);
    }
    if (out.addrOptionsWindowInit >= textBase) {
        const size_t optOff = static_cast<size_t>(out.addrOptionsWindowInit - textBase);
        const size_t optSpan = std::min<size_t>(0x1C00, textSize - optOff);

        const uintptr_t cbHit = FindImm32(textPtr + optOff, optSpan, out.addrOptionsWindowInit, 0x0072C364u);
        if (cbHit != 0) {
            const size_t cbOff = static_cast<size_t>(cbHit - textBase);
            for (size_t d = 4; d <= 18 && cbOff + d + 5 <= textSize; ++d) {
                if (textPtr[cbOff + d] == 0xE8) {
                    int32_t rel = 0;
                    std::memcpy(&rel, textPtr + cbOff + d + 1, 4);
                    const uintptr_t findFn = textBase + cbOff + d + 5 + static_cast<uintptr_t>(static_cast<intptr_t>(rel));
                    if (findFn >= textBase && findFn < textEnd) {
                        out.addrGuiFindControl = findFn;
                        for (size_t k = d + 5; k + 6 <= d + 32 && cbOff + k + 6 <= textSize; ++k) {
                            const uint8_t* p = textPtr + cbOff + k;
                            if (p[0] == 0x8B && (p[1] & 0xC0u) == 0x80u) {
                                uint32_t disp = 0;
                                std::memcpy(&disp, p + 2, 4);
                                if (disp >= 0x50 && disp <= 0x180 && out.optFullscreenOffset == 0) {
                                    out.optFullscreenOffset = disp;
                                }
                            } else if (p[0] == 0x89 && (p[1] & 0xC0u) == 0x80u) {
                                uint32_t disp = 0;
                                std::memcpy(&disp, p + 2, 4);
                                if (disp >= 0x180 && disp <= 0x380 && out.guiControlCheckedOffset == 0) {
                                    out.guiControlCheckedOffset = disp;
                                }
                            }
                        }
                    }
                    break;
                }
            }
        }

        // Resolution filter: `cmp dword ptr [eax], 640h` -> jump to `mov r32, [eax+8]; push r32; call`
        static constexpr uint8_t kCmp640[6] = { 0x81, 0x38, 0x40, 0x06, 0x00, 0x00 };
        if (const uint8_t* cmp640 = FindBytes(textPtr + optOff, optSpan, kCmp640, sizeof(kCmp640))) {
            static constexpr uint8_t kBpp1[5] = { 0x8B, 0x40, 0x08, 0x50, 0xE8 };
            static constexpr uint8_t kBpp2[5] = { 0x8B, 0x48, 0x08, 0x51, 0xE8 };
            static constexpr uint8_t kBpp3[5] = { 0x8B, 0x50, 0x08, 0x52, 0xE8 };
            const size_t afterCmp = static_cast<size_t>(cmp640 - textPtr) + 0x40;
            const size_t bppSpan = std::min<size_t>(0x160, textSize - afterCmp);
            const uint8_t* bppHit = FindBytes(textPtr + afterCmp, bppSpan, kBpp1, 5);
            if (!bppHit) bppHit = FindBytes(textPtr + afterCmp, bppSpan, kBpp2, 5);
            if (!bppHit) bppHit = FindBytes(textPtr + afterCmp, bppSpan, kBpp3, 5);
            if (bppHit) {
                const uintptr_t patchAddr = textBase + static_cast<uintptr_t>(cmp640 - textPtr);
                const uintptr_t targetAddr = textBase + static_cast<uintptr_t>(bppHit - textPtr);
                const int32_t jmpRel = static_cast<int32_t>(static_cast<intptr_t>(targetAddr) - static_cast<intptr_t>(patchAddr + 5));
                out.addrResFilterPatch = patchAddr;
                out.resFilterPatchLen = 6;
                std::memcpy(out.resFilterExpected, kCmp640, 6);
                out.resFilterPatch[0] = 0xE9;
                std::memcpy(out.resFilterPatch + 1, &jmpRel, 4);
                out.resFilterPatch[5] = 0x90;
            }
        }
    }

    // 7. ChangeResolution & g_Root -> engine3D offset via OptionsWindow Apply ("ResListRadioButton")
    for (uintptr_t cur = textBase;;) {
        const uintptr_t hit = FindImm32(textPtr, textSize, textBase, 0x0072C4FCu, cur);
        if (!hit) break;
        if (out.addrOptionsWindowInit == 0 || hit < out.addrOptionsWindowInit) {
            const size_t hitOff = static_cast<size_t>(hit - textBase);
            const size_t scanEnd = (out.addrOptionsWindowInit > hit)
                ? static_cast<size_t>(out.addrOptionsWindowInit - textBase)
                : std::min(textSize, hitOff + 0x1600);
            for (size_t off = hitOff; off + 5 <= scanEnd; ++off) {
                if (textPtr[off] == 0xE8) {
                    int32_t rel = 0;
                    std::memcpy(&rel, textPtr + off + 1, 4);
                    const uintptr_t tgt = textBase + off + 5 + static_cast<uintptr_t>(static_cast<intptr_t>(rel));
                    if (tgt >= textBase && tgt < textBase + 0x25000 && tgt + 0x80 <= textEnd) {
                        const uint8_t* fn = reinterpret_cast<const uint8_t*>(tgt);
                        static constexpr uint8_t kRet10[3] = { 0xC2, 0x10, 0x00 };
                        const bool hasRet10 = FindBytes(fn, 0x80, kRet10, 3) != nullptr;
                        const bool hasRootRef = (out.addrGlobalRootPtr != 0) &&
                            (FindBytes(fn, 0x80, &out.addrGlobalRootPtr, 4) != nullptr);
                        const bool validEntry =
                            (fn[0] == 0x8B && fn[1] == 0x54 && fn[2] == 0x24 && fn[3] == 0x10) ||
                            (fn[0] == 0x55 && fn[1] == 0x8B && fn[2] == 0xEC);
                        if (hasRet10 && (hasRootRef || validEntry)) {
                            out.addrChangeResolution = tgt;
                            if (off >= 0x30) {
                                for (size_t back = 6; back <= 0x30; ++back) {
                                    const uint8_t* p = textPtr + off - back;
                                    if (p[0] == 0x8B && (p[1] & 0xC0u) == 0x80u) {
                                        uint32_t disp = 0;
                                        std::memcpy(&disp, p + 2, 4);
                                        if (disp >= 0x50 && disp <= 0x150) {
                                            out.rootEngine3DOffset = disp;
                                            break;
                                        }
                                    }
                                }
                            }
                            break;
                        }
                    }
                }
            }
            if (out.addrChangeResolution != 0) break;
        }
        cur = hit + 4;
    }

    SW_LOG_INFO("SW3 anchors: Tex=0x%08X TexEx=0x%08X MouseCoop=0x%08X LayerMgr=0x%08X OptErr=0x%08X",
                static_cast<uint32_t>(hitLoadTex),
                static_cast<uint32_t>(hitLoadTexEx),
                static_cast<uint32_t>(mouseCoopHit),
                static_cast<uint32_t>(firstLayerMgrHit),
                static_cast<uint32_t>(optErrHit));
    SW_LOG_INFO("SW3 scan: LoadTex=0x%08X LoadTexEx=0x%08X RenderCall=0x%08X->0x%08X Layer17=0x%08X SetCoop=0x%08X InputPoll=0x%08X",
                static_cast<uint32_t>(out.addrLoadTexture),
                static_cast<uint32_t>(out.addrLoadTextureEx),
                static_cast<uint32_t>(out.addrRenderAllLayersCallSite),
                static_cast<uint32_t>(out.addrRenderAllLayers),
                static_cast<uint32_t>(out.addrLayer17Ctor),
                static_cast<uint32_t>(out.addrSetDeviceCoopLevel),
                static_cast<uint32_t>(out.addrInputPoll));
    SW_LOG_INFO("SW3 scan: ChangeRes=0x%08X OptInit=0x%08X GuiFind=0x%08X Root=0x%08X (+0x%zX) OptFS=+0x%zX Checked=+0x%zX ResFilter=0x%08X",
                static_cast<uint32_t>(out.addrChangeResolution),
                static_cast<uint32_t>(out.addrOptionsWindowInit),
                static_cast<uint32_t>(out.addrGuiFindControl),
                static_cast<uint32_t>(out.addrGlobalRootPtr),
                out.rootEngine3DOffset,
                out.optFullscreenOffset,
                out.guiControlCheckedOffset,
                static_cast<uint32_t>(out.addrResFilterPatch));

    // SW3 OptionsWindow struct layout differs from SW1/SW2 (OptFS=+0xB0, ChangeRes/ResFilter unmapped);
    // hooking OptionsWindowInit with unverified offsets corrupts memory when opening Options.
    if (out.addrOptionsWindowInit != 0) {
        SW_LOG_INFO("SW3: Disabling OptionsWindowInit hook (scanned candidate 0x%08X has unverified SW3 struct layout)",
                    static_cast<uint32_t>(out.addrOptionsWindowInit));
        out.addrOptionsWindowInit = 0;
    }

    return out.addrLoadTexture != 0 || out.addrLoadTextureEx != 0 ||
           out.addrSetDeviceCoopLevel != 0 || out.addrInputPoll != 0 ||
           out.addrLayer17Ctor != 0 || out.addrOptionsWindowInit != 0 ||
           out.addrRenderAllLayersCallSite != 0;
}

bool InstallHooksForActiveProfile() {
    if (!g_activeProfile) return false;

    if (MH_Initialize() != MH_OK) {
        SW_LOG_ERROR("MH_Initialize failed");
        return false;
    }

    auto createAndEnable = [](uintptr_t addr, void* detour, void** orig, const char* name) -> bool {
        if (addr == 0) {
            SW_LOG_INFO("Skipping %s hook (address not found in active profile)", name);
            return true;
        }
        if (HasShortLoopIntoPrologue(reinterpret_cast<const uint8_t*>(addr))) {
            SW_LOG_ERROR("Skipping %s hook @ 0x%08X (short loop targets bytes 1..4 of prologue)",
                         name, static_cast<uint32_t>(addr));
            return false;
        }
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
    ok &= createAndEnable(g_activeProfile->addrLoadTexture,        reinterpret_cast<void*>(&Hook_LoadTexture),        reinterpret_cast<void**>(&g_origLoadTexture),        "LoadTexture");
    ok &= createAndEnable(g_activeProfile->addrLoadTextureEx,      reinterpret_cast<void*>(&Hook_LoadTextureEx),      reinterpret_cast<void**>(&g_origLoadTextureEx),      "LoadTextureEx");
    if (g_activeProfile->addrRenderAllLayersCallSite != 0 && g_activeProfile->addrRenderAllLayers != 0) {
        const uintptr_t callSite = g_activeProfile->addrRenderAllLayersCallSite;
        auto* ptr = reinterpret_cast<uint8_t*>(callSite);
        int32_t origRel = 0;
        std::memcpy(&origRel, ptr + 1, sizeof(origRel));
        const uintptr_t resolvedTarget = callSite + 5 + static_cast<uintptr_t>(static_cast<intptr_t>(origRel));
        if (ptr[0] == 0xE8 && resolvedTarget == g_activeProfile->addrRenderAllLayers) {
            g_origRenderAllLayers = reinterpret_cast<FnRenderAllLayers>(g_activeProfile->addrRenderAllLayers);
            std::memcpy(g_origRenderCallBytes, ptr, sizeof(g_origRenderCallBytes));
            const uintptr_t hookAddr = reinterpret_cast<uintptr_t>(&Hook_RenderAllLayers);
            const int32_t newRel = static_cast<int32_t>(static_cast<intptr_t>(hookAddr) - static_cast<intptr_t>(callSite + 5));
            uint8_t patch[5] = { 0xE8, 0, 0, 0, 0 };
            std::memcpy(patch + 1, &newRel, sizeof(newRel));
            DWORD oldProt = 0;
            if (VirtualProtect(ptr, sizeof(patch), PAGE_EXECUTE_READWRITE, &oldProt)) {
                std::memcpy(ptr, patch, sizeof(patch));
                VirtualProtect(ptr, sizeof(patch), oldProt, &oldProt);
                FlushInstructionCache(GetCurrentProcess(), ptr, sizeof(patch));
                g_renderCallPatched = true;
                SW_LOG_INFO("Patched RenderAllLayers call site @ 0x%08X -> 0x%08X",
                            static_cast<uint32_t>(callSite), static_cast<uint32_t>(g_activeProfile->addrRenderAllLayers));
            } else {
                SW_LOG_ERROR("VirtualProtect failed for RenderAllLayers call site @ 0x%08X", static_cast<uint32_t>(callSite));
                ok = false;
            }
        } else {
            SW_LOG_ERROR("RenderAllLayers call site mismatch @ 0x%08X (op=0x%02X target=0x%08X)",
                         static_cast<uint32_t>(callSite), ptr[0], static_cast<uint32_t>(resolvedTarget));
            ok = false;
        }
    } else if (g_activeProfile->addrRenderAllLayers != 0) {
        ok &= createAndEnable(g_activeProfile->addrRenderAllLayers, reinterpret_cast<void*>(&Hook_RenderAllLayers), reinterpret_cast<void**>(&g_origRenderAllLayers), "RenderAllLayers");
    }
    ok &= createAndEnable(g_activeProfile->addrLayer17Ctor,        reinterpret_cast<void*>(&Hook_Layer17Ctor),        reinterpret_cast<void**>(&g_origLayer17Ctor),        "Layer17Ctor");
    ok &= createAndEnable(g_activeProfile->addrSetDeviceCoopLevel, reinterpret_cast<void*>(&Hook_SetDeviceCoopLevel), reinterpret_cast<void**>(&g_origSetDeviceCoopLevel), "SetDeviceCoopLevel");
    ok &= createAndEnable(g_activeProfile->addrInputPoll,          reinterpret_cast<void*>(&Hook_InputPoll),          reinterpret_cast<void**>(&g_origInputPoll),          "InputPoll");
    ok &= createAndEnable(g_activeProfile->addrChangeResolution,   reinterpret_cast<void*>(&Hook_ChangeResolution),   reinterpret_cast<void**>(&g_origChangeResolution),   "ChangeResolution");
    ok &= createAndEnable(g_activeProfile->addrOptionsWindowInit,  reinterpret_cast<void*>(&Hook_OptionsWindowInit),  reinterpret_cast<void**>(&g_origOptionsWindowInit),  "OptionsWindowInit");

    InstallDirectInput8Hooks();

    PatchResolutionFilter();

    g_installed = ok;
    if (!ok) {
        SW_LOG_ERROR("One or more engine hooks failed; continuing with partial/no hooks");
    }
    return ok;
}

} // namespace

bool EngineHooks::Install() {
    if (g_installed) return true;
    if (!VerifyStarWolvesExePE()) {
        return false;
    }
    return InstallHooksForActiveProfile();
}

void EngineHooks::EnsureInstalledDeferred() {
    if (g_installed || !g_deferredSw3Pending) {
        return;
    }
    if (g_deferredAttempted.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    if (ScanStarWolves3Profile(g_runtimeProfile)) {
        g_activeProfile = &g_runtimeProfile;
        InstallHooksForActiveProfile();
    } else {
        SW_LOG_ERROR("SW3 runtime scan failed; continuing without EngineHooks");
    }
}

void EngineHooks::Uninstall() {
    {
        std::lock_guard<std::mutex> lock(g_inputQueueMutex);
        g_mouseQueue.clear();
        g_kbQueue.clear();
    }
    g_diMouseDevice.store(nullptr, std::memory_order_release);
    g_diKeyboardDevice.store(nullptr, std::memory_order_release);
    g_inputObj = nullptr;
    g_cursorLeadActive = false;
    g_cursorLeadX = 0.0f;
    g_cursorLeadY = 0.0f;
    g_cursorUpdateHzX10.store(0, std::memory_order_relaxed);
    g_di8HooksInstalled = false;
    g_hookedDI8CreateDevAddr = 0;
    g_hookedDIDevSetPropAddr = 0;
    g_hookedDIDevStateAddr = 0;
    g_hookedDIDevDataAddr = 0;
    g_hookedDIDevCoopAddr = 0;
    if (!g_installed) return;
    if (g_renderCallPatched && g_activeProfile && g_activeProfile->addrRenderAllLayersCallSite != 0) {
        auto* ptr = reinterpret_cast<uint8_t*>(g_activeProfile->addrRenderAllLayersCallSite);
        DWORD oldProt = 0;
        if (VirtualProtect(ptr, sizeof(g_origRenderCallBytes), PAGE_EXECUTE_READWRITE, &oldProt)) {
            std::memcpy(ptr, g_origRenderCallBytes, sizeof(g_origRenderCallBytes));
            VirtualProtect(ptr, sizeof(g_origRenderCallBytes), oldProt, &oldProt);
            FlushInstructionCache(GetCurrentProcess(), ptr, sizeof(g_origRenderCallBytes));
        }
        g_renderCallPatched = false;
    }
    if (g_resFilterPatched && g_activeProfile) {
        auto* ptr = reinterpret_cast<uint8_t*>(g_activeProfile->addrResFilterPatch);
        const size_t len = g_activeProfile->resFilterPatchLen;
        DWORD oldProt = 0;
        if (VirtualProtect(ptr, len, PAGE_EXECUTE_READWRITE, &oldProt)) {
            std::memcpy(ptr, g_origResFilterBytes, len);
            VirtualProtect(ptr, len, oldProt, &oldProt);
            FlushInstructionCache(GetCurrentProcess(), ptr, len);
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

    if (!g_installed || !g_origChangeResolution || !g_activeProfile ||
        g_activeProfile->addrGlobalRootPtr == 0 || g_activeProfile->rootEngine3DOffset == 0) {
        return;
    }

    const uintptr_t root = *reinterpret_cast<const uintptr_t*>(g_activeProfile->addrGlobalRootPtr);
    if (!root) {
        return;
    }
    void* engine3D = *reinterpret_cast<void* const*>(root + g_activeProfile->rootEngine3DOffset);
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

void EngineHooks::UpdateSmoothCursor(uint32_t virtW, uint32_t virtH) {
    const Config& cfg = Config::Get();
    void* mouseDev = g_diMouseDevice.load(std::memory_order_acquire);
    if (!cfg.smoothCursor || !g_inputObj || !mouseDev || !g_origDIDevGetData) {
        if (g_cursorLeadActive && g_inputObj) {
            auto* base = reinterpret_cast<uint8_t*>(g_inputObj);
            *reinterpret_cast<float*>(base + 0x824) = g_cursorBaseX;
            *reinterpret_cast<float*>(base + 0x828) = g_cursorBaseY;
            g_cursorLeadX = 0.0f;
            g_cursorLeadY = 0.0f;
            g_cursorLeadActive = false;
        }
        g_cursorUpdateHzX10.store(0, std::memory_order_relaxed);
        g_hzFrameCount = 0;
        g_hzWindowStart.QuadPart = 0;
        return;
    }

    int32_t newDx = 0;
    int32_t newDy = 0;
    HRESULT drainHr = S_OK;
    {
        std::lock_guard<std::mutex> lock(g_inputQueueMutex);
        drainHr = DrainRealDeviceData(mouseDev, g_mouseQueue, true, &newDx, &newDy);
    }
    if (FAILED(drainHr)) {
        return;
    }

    auto* base = reinterpret_cast<uint8_t*>(g_inputObj);
    const uint32_t flags = *reinterpret_cast<const uint32_t*>(base + 0x848);
    if ((flags & 0x01u) == 0u || (flags & 0x10u) != 0u) {
        if (g_cursorLeadActive) {
            *reinterpret_cast<float*>(base + 0x824) = g_cursorBaseX;
            *reinterpret_cast<float*>(base + 0x828) = g_cursorBaseY;
            g_cursorLeadX = 0.0f;
            g_cursorLeadY = 0.0f;
            g_cursorLeadActive = false;
        }
        return;
    }

    float sens = *reinterpret_cast<const float*>(base + 0x14);
    if (!(sens > 0.001f && sens < 20.0f)) {
        sens = 1.0f;
    }

    g_cursorLeadX += static_cast<float>(newDx) * sens;
    g_cursorLeadY += static_cast<float>(newDy) * sens;

    float minX = 0.0f;
    float minY = 0.0f;
    float maxX = static_cast<float>((virtW > 1u ? virtW : 1920u) - 1u);
    float maxY = static_cast<float>((virtH > 1u ? virtH : 1080u) - 1u);
    if ((flags & 0x08u) != 0u) {
        const int32_t rx = *reinterpret_cast<const int32_t*>(base + 0x838);
        const int32_t ry = *reinterpret_cast<const int32_t*>(base + 0x83C);
        const int32_t rw = *reinterpret_cast<const int32_t*>(base + 0x840);
        const int32_t rh = *reinterpret_cast<const int32_t*>(base + 0x844);
        if (rw > 0 && rh > 0) {
            minX = static_cast<float>(rx);
            minY = static_cast<float>(ry);
            maxX = static_cast<float>(rx + rw - 1);
            maxY = static_cast<float>(ry + rh - 1);
        }
    }

    const float predX = std::clamp(g_cursorBaseX + g_cursorLeadX, minX, maxX);
    const float predY = std::clamp(g_cursorBaseY + g_cursorLeadY, minY, maxY);
    g_cursorLeadX = predX - g_cursorBaseX;
    g_cursorLeadY = predY - g_cursorBaseY;

    *reinterpret_cast<float*>(base + 0x824) = predX;
    *reinterpret_cast<float*>(base + 0x828) = predY;
    g_cursorLeadActive = true;

    DebugOverlay::UpdateDirectInputMousePos(predX, predY);

    LARGE_INTEGER now{}, freq{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    if (g_hzWindowStart.QuadPart == 0) {
        g_hzWindowStart = now;
        g_hzFrameCount = 1;
    } else {
        ++g_hzFrameCount;
        const double dt = static_cast<double>(now.QuadPart - g_hzWindowStart.QuadPart) /
                          static_cast<double>(freq.QuadPart);
        if (dt >= 0.5) {
            const float hz = static_cast<float>(static_cast<double>(g_hzFrameCount) / dt);
            g_cursorUpdateHzX10.store(static_cast<uint32_t>(hz * 10.0f), std::memory_order_relaxed);
            g_hzWindowStart = now;
            g_hzFrameCount = 0;
        }
    }
}

InputFixStats EngineHooks::GetInputFixStats() {
    InputFixStats st;
    st.di8HooksActive = (g_hookedDIDevDataAddr != 0);
    st.smoothCursorActive = Config::Get().smoothCursor && (g_inputObj != nullptr) && (g_origDIDevGetData != nullptr);
    st.bufferSize = g_diBufferSize.load(std::memory_order_relaxed);
    st.overflowsPrevented = g_inputOverflowsPrevented.load(std::memory_order_relaxed);
    st.eventsCoalesced = g_inputEventsCoalesced.load(std::memory_order_relaxed);
    st.peakQueueDepth = g_inputPeakQueueDepth.load(std::memory_order_relaxed);
    st.cursorUpdateHz = static_cast<float>(g_cursorUpdateHzX10.load(std::memory_order_relaxed)) * 0.1f;
    return st;
}

} // namespace sw
