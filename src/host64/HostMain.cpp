#include "../config/Config.h"
#include "../config/Logger.h"
#include "../dx12/DX12Backend.h"
#include "../ipc/BridgeProtocol.h"

#include <Windows.h>
#include <algorithm>
#include <cstring>
#include <string>

namespace {

std::string ParseArg(const char* cmdLine, const char* key) {
    if (!cmdLine || !key) return {};
    const char* found = std::strstr(cmdLine, key);
    if (!found) return {};
    const char* p = found + std::strlen(key);
    if (*p == '"') {
        ++p;
        const char* end = std::strchr(p, '"');
        return end ? std::string(p, end) : std::string(p);
    }
    const char* end = p;
    while (*end && *end != ' ' && *end != '\t') ++end;
    return std::string(p, end);
}

std::string GetExeDir() {
    char buf[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, buf, MAX_PATH);
    std::string s(buf);
    size_t pos = s.find_last_of("\\/");
    return (pos != std::string::npos) ? s.substr(0, pos + 1) : ".\\";
}

} // namespace

int WINAPI WinMain(HINSTANCE, HINSTANCE, LPSTR, int) {
    using namespace sw;
    using namespace sw::ipc;

    const char* cmdLine = GetCommandLineA();
    const std::string shmName   = ParseArg(cmdLine, "--shm=");
    const std::string evC2HName = ParseArg(cmdLine, "--ev-c2h=");
    const std::string evH2CName = ParseArg(cmdLine, "--ev-h2c=");
    if (shmName.empty() || evC2HName.empty() || evH2CName.empty()) {
        return 10;
    }

    HANDLE hMap = OpenFileMappingA(FILE_MAP_ALL_ACCESS, FALSE, shmName.c_str());
    if (!hMap) {
        return 11;
    }
    auto* basePtr = static_cast<uint8_t*>(MapViewOfFile(hMap, FILE_MAP_ALL_ACCESS, 0, 0, kBridgeShmSize));
    if (!basePtr) {
        CloseHandle(hMap);
        return 12;
    }

    HANDLE hEvC2H = OpenEventA(EVENT_ALL_ACCESS, FALSE, evC2HName.c_str());
    HANDLE hEvH2C = OpenEventA(EVENT_ALL_ACCESS, FALSE, evH2CName.c_str());
    if (!hEvC2H || !hEvH2C) {
        if (hEvC2H) CloseHandle(hEvC2H);
        if (hEvH2C) CloseHandle(hEvH2C);
        UnmapViewOfFile(basePtr);
        CloseHandle(hMap);
        return 13;
    }

    auto* hdr = reinterpret_cast<BridgeShmHeader*>(basePtr);
    if (hdr->magic != kBridgeMagic || hdr->version != kBridgeVersion) {
        hdr->hostError = 1;
        SetEvent(hEvH2C);
        CloseHandle(hEvC2H);
        CloseHandle(hEvH2C);
        UnmapViewOfFile(basePtr);
        CloseHandle(hMap);
        return 14;
    }

    HANDLE hClientProc = OpenProcess(PROCESS_DUP_HANDLE | SYNCHRONIZE, FALSE, hdr->clientPid);
    if (!hClientProc) {
        hdr->hostError = 1;
        SetEvent(hEvH2C);
        CloseHandle(hEvC2H);
        CloseHandle(hEvH2C);
        UnmapViewOfFile(basePtr);
        CloseHandle(hMap);
        return 15;
    }

    const std::string gameDir = hdr->gameDir[0] ? std::string(hdr->gameDir) : GetExeDir();
    const std::string exeDir  = GetExeDir();

    auto& cfg = Config::Get();
    cfg.LoadFromDirectory(gameDir);
    Logger::Init(gameDir + "sw_dx12_host64.log", static_cast<LogLevel>(cfg.logLevel));
    SW_LOG_INFO("=== Star Wolves DX12 64-bit Bridge Host Starting ===");
    SW_LOG_INFO("GameDir='%s' ExeDir='%s' ClientPID=%u", gameDir.c_str(), exeDir.c_str(), hdr->clientPid);

    DX12Backend backend;
    if (!backend.InitHeadless(hdr->width, hdr->height, hdr->virtualWidth, hdr->virtualHeight, exeDir, hClientProc)) {
        SW_LOG_ERROR("DX12Backend::InitHeadless failed");
        hdr->hostError = 1;
        SetEvent(hEvH2C);
        Logger::Shutdown();
        CloseHandle(hClientProc);
        CloseHandle(hEvC2H);
        CloseHandle(hEvH2C);
        UnmapViewOfFile(basePtr);
        CloseHandle(hMap);
        return 16;
    }

    hdr->hostPid = GetCurrentProcessId();
    hdr->dxrTier = backend.GetDxrTier();
    std::memset(hdr->hostBackendName, 0, sizeof(hdr->hostBackendName));
    std::strncpy(hdr->hostBackendName, backend.GetBackendName(), sizeof(hdr->hostBackendName) - 1);
    hdr->sharedTexHandleInClient = backend.GetClientSharedTexHandle();
    hdr->sharedFenceHandleInClient = backend.GetClientSharedFenceHandle();
    hdr->sharedTargetGeneration = backend.GetSharedTargetGeneration();
    hdr->stats = ToBridgeStats(backend.GetStats());
    hdr->hostError = 0;
    hdr->hostReady = 1;
    SetEvent(hEvH2C);

    uint8_t* cmdBase = basePtr + kBridgeHeaderSize;
    HANDLE waitHandles[2] = { hEvC2H, hClientProc };
    bool running = true;

    while (running) {
        DWORD w = WaitForMultipleObjects(2, waitHandles, FALSE, INFINITE);
        if (w != WAIT_OBJECT_0) {
            SW_LOG_INFO("Client process exited or wait ended (w=%lu); shutting down host", w);
            break;
        }

        backend.GetOverrides() = FromBridgeOverrides(hdr->overrides);

        const uint32_t totalBytes = std::min(hdr->cmdBytesUsed, kBridgeCmdCapacity);
        uint32_t cursor = 0;
        while (cursor + sizeof(BridgeCmdHeader) <= totalBytes) {
            const auto* ch = reinterpret_cast<const BridgeCmdHeader*>(cmdBase + cursor);
            cursor += sizeof(BridgeCmdHeader);
            if (cursor + ch->payloadBytes > totalBytes) {
                SW_LOG_ERROR("Corrupt IPC command payloadBytes=%u at cursor=%u/%u",
                             ch->payloadBytes, cursor, totalBytes);
                break;
            }
            const uint8_t* payload = cmdBase + cursor;

            switch (ch->type) {
            case BridgeCmdType::CreateBuffer: {
                const auto* p = reinterpret_cast<const BridgeCreateBufferCmd*>(payload);
                BufferDesc bd{};
                bd.sizeBytes  = p->sizeBytes;
                bd.isIndex    = p->isIndex != 0;
                bd.isDynamic  = p->isDynamic != 0;
                bd.index32Bit = p->index32Bit != 0;
                const void* initData = (p->hasInitialData && ch->payloadBytes >= sizeof(*p) + p->sizeBytes)
                    ? (payload + sizeof(*p))
                    : nullptr;
                backend.CreateBufferWithHandle(p->handle, bd, initData);
                break;
            }
            case BridgeCmdType::UpdateBuffer: {
                const auto* p = reinterpret_cast<const BridgeUpdateBufferCmd*>(payload);
                if (ch->payloadBytes >= sizeof(*p) + p->sizeBytes) {
                    backend.UpdateBuffer(p->handle, p->offset, p->sizeBytes, payload + sizeof(*p));
                }
                break;
            }
            case BridgeCmdType::DestroyBuffer: {
                const auto* p = reinterpret_cast<const BridgeDestroyHandleCmd*>(payload);
                backend.DestroyBuffer(p->handle);
                break;
            }
            case BridgeCmdType::CreateTexture: {
                const auto* p = reinterpret_cast<const BridgeCreateTextureCmd*>(payload);
                TextureDesc td{};
                td.width          = p->width;
                td.height         = p->height;
                td.mipLevels      = p->mipLevels;
                td.format         = static_cast<RHIFormat>(p->format);
                td.isRenderTarget = p->isRenderTarget != 0;
                td.isDynamic      = p->isDynamic != 0;
                td.debugName      = p->debugName;
                backend.CreateTextureWithHandle(p->handle, td);
                break;
            }
            case BridgeCmdType::UpdateTextureMip: {
                const auto* p = reinterpret_cast<const BridgeUpdateTextureMipCmd*>(payload);
                if (ch->payloadBytes >= sizeof(*p) + p->dataBytes) {
                    backend.UpdateTextureMip(p->handle, p->mip, payload + sizeof(*p), p->rowPitch);
                }
                break;
            }
            case BridgeCmdType::SetTextureDebugName: {
                const auto* p = reinterpret_cast<const BridgeSetTexNameCmd*>(payload);
                backend.SetTextureDebugName(p->handle, p->name);
                break;
            }
            case BridgeCmdType::DestroyTexture: {
                const auto* p = reinterpret_cast<const BridgeDestroyHandleCmd*>(payload);
                backend.DestroyTexture(p->handle);
                break;
            }
            case BridgeCmdType::Clear: {
                const auto* p = reinterpret_cast<const BridgeClearCmd*>(payload);
                backend.Clear(p->color != 0, p->depth != 0, p->stencil != 0, p->argb, p->z, p->s);
                break;
            }
            case BridgeCmdType::BeginFrame: {
                backend.BeginFrame();
                break;
            }
            case BridgeCmdType::Draw: {
                const auto* p = reinterpret_cast<const BridgeDrawCmd*>(payload);
                backend.Draw(static_cast<PrimitiveType>(p->prim), p->vb, p->startVertex, p->primCount, p->state);
                break;
            }
            case BridgeCmdType::DrawIndexed: {
                const auto* p = reinterpret_cast<const BridgeDrawIndexedCmd*>(payload);
                backend.DrawIndexed(static_cast<PrimitiveType>(p->prim), p->vb, p->ib,
                                    p->baseVertex, p->startIndex, p->primCount, p->state);
                break;
            }
            case BridgeCmdType::DrawUser: {
                const auto* p = reinterpret_cast<const BridgeDrawUserCmd*>(payload);
                const uint32_t vbBytes = p->vcount * p->stride;
                const void* vdata = payload + sizeof(*p);
                const void* idata = p->hasIndices ? (payload + sizeof(*p) + vbBytes) : nullptr;
                backend.DrawUser(static_cast<PrimitiveType>(p->prim), vdata, p->vcount, p->stride,
                                 idata, p->icount, p->index32 != 0, p->state);
                break;
            }
            case BridgeCmdType::Resize: {
                const auto* p = reinterpret_cast<const BridgeResizeCmd*>(payload);
                if (backend.ResizeHeadless(p->width, p->height, p->virtualWidth, p->virtualHeight)) {
                    hdr->sharedTexHandleInClient = backend.GetClientSharedTexHandle();
                    hdr->sharedTargetGeneration  = backend.GetSharedTargetGeneration();
                }
                hdr->stats = ToBridgeStats(backend.GetStats());
                break;
            }
            case BridgeCmdType::EndFrame: {
                uint64_t hostSig = 0;
                backend.EndFrameHeadless(hdr->clientDoneFenceValue, hostSig);
                hdr->hostSignalFenceValue = hostSig;
                hdr->stats = ToBridgeStats(backend.GetStats());
                break;
            }
            case BridgeCmdType::Shutdown: {
                running = false;
                break;
            }
            }

            cursor = AlignBridgeUp(cursor + ch->payloadBytes, 8u);
        }

        if (hdr->shutdownRequested) {
            running = false;
        }
        hdr->cmdBytesUsed = 0;
        hdr->cmdIsFlushOnly = 0;
        SetEvent(hEvH2C);
    }

    backend.Shutdown();
    SW_LOG_INFO("=== Star Wolves DX12 64-bit Bridge Host Shutdown ===");
    Logger::Shutdown();

    CloseHandle(hClientProc);
    CloseHandle(hEvC2H);
    CloseHandle(hEvH2C);
    UnmapViewOfFile(basePtr);
    CloseHandle(hMap);
    return 0;
}
