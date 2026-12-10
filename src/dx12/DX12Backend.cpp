#include "DX12Backend.h"
#include "../config/Config.h"
#include "../config/Logger.h"

#if !defined(SW_DX12_HEADLESS_HOST)
#include <imgui.h>
#include <imgui_impl_dx12.h>
#endif
#include <d3d9.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>

namespace sw {

namespace {

HMODULE LoadSystemDLL(const char* dllName) {
    char sysDir[MAX_PATH] = {};
    GetSystemDirectoryA(sysDir, MAX_PATH);
    std::string fullPath = std::string(sysDir) + "\\" + dllName;
    HMODULE mod = LoadLibraryA(fullPath.c_str());
    if (!mod) {
        mod = LoadLibraryA(dllName);
    }
    return mod;
}

uint32_t PrimCountToVertexCount(PrimitiveType prim, uint32_t primCount) {
    switch (prim) {
    case PrimitiveType::PointList:     return primCount;
    case PrimitiveType::LineList:      return primCount * 2;
    case PrimitiveType::LineStrip:     return primCount + 1;
    case PrimitiveType::TriangleList:  return primCount * 3;
    case PrimitiveType::TriangleStrip: return primCount + 2;
    case PrimitiveType::TriangleFan:   return primCount + 2;
    }
    return 0;
}

D3D_PRIMITIVE_TOPOLOGY ToD3D12Topology(PrimitiveType prim) {
    switch (prim) {
    case PrimitiveType::PointList:     return D3D_PRIMITIVE_TOPOLOGY_POINTLIST;
    case PrimitiveType::LineList:      return D3D_PRIMITIVE_TOPOLOGY_LINELIST;
    case PrimitiveType::LineStrip:     return D3D_PRIMITIVE_TOPOLOGY_LINESTRIP;
    case PrimitiveType::TriangleList:  return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    case PrimitiveType::TriangleStrip: return D3D_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP;
    case PrimitiveType::TriangleFan:   return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
    }
    return D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
}

DXGI_FORMAT ToDXGIFormat(RHIFormat fmt) {
    switch (fmt) {
    case RHIFormat::BC1_UNorm: return DXGI_FORMAT_BC1_UNORM;
    case RHIFormat::BC2_UNorm: return DXGI_FORMAT_BC2_UNORM;
    case RHIFormat::BC3_UNorm: return DXGI_FORMAT_BC3_UNORM;
    case RHIFormat::BC7_UNorm: return DXGI_FORMAT_BC7_UNORM;
    default:                   return DXGI_FORMAT_B8G8R8A8_UNORM;
    }
}

bool IsCompressedFormat(RHIFormat fmt) {
    return fmt == RHIFormat::BC1_UNorm || fmt == RHIFormat::BC2_UNorm ||
           fmt == RHIFormat::BC3_UNorm || fmt == RHIFormat::BC7_UNorm;
}

void ConvertMipToBGRA8(RHIFormat fmt, uint32_t w, uint32_t h, const uint8_t* src, uint32_t srcPitch, std::vector<uint8_t>& dst) {
    dst.resize(static_cast<size_t>(w) * h * 4);
    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* row = src + static_cast<size_t>(y) * srcPitch;
        uint8_t* out = dst.data() + static_cast<size_t>(y) * w * 4;
        switch (fmt) {
        case RHIFormat::B8G8R8X8_UNorm:
            for (uint32_t x = 0; x < w; ++x) {
                out[x * 4 + 0] = row[x * 4 + 0];
                out[x * 4 + 1] = row[x * 4 + 1];
                out[x * 4 + 2] = row[x * 4 + 2];
                out[x * 4 + 3] = 0xFF;
            }
            break;
        case RHIFormat::R8G8B8_Expand:
            for (uint32_t x = 0; x < w; ++x) {
                out[x * 4 + 0] = row[x * 3 + 0];
                out[x * 4 + 1] = row[x * 3 + 1];
                out[x * 4 + 2] = row[x * 3 + 2];
                out[x * 4 + 3] = 0xFF;
            }
            break;
        case RHIFormat::R5G6B5_Expand: {
            const auto* s16 = reinterpret_cast<const uint16_t*>(row);
            for (uint32_t x = 0; x < w; ++x) {
                uint16_t v = s16[x];
                uint8_t r = static_cast<uint8_t>(((v >> 11) & 0x1F) * 255 / 31);
                uint8_t g = static_cast<uint8_t>(((v >> 5)  & 0x3F) * 255 / 63);
                uint8_t b = static_cast<uint8_t>((v & 0x1F) * 255 / 31);
                out[x * 4 + 0] = b; out[x * 4 + 1] = g; out[x * 4 + 2] = r; out[x * 4 + 3] = 0xFF;
            }
            break;
        }
        case RHIFormat::A1R5G5B5_Expand: {
            const auto* s16 = reinterpret_cast<const uint16_t*>(row);
            for (uint32_t x = 0; x < w; ++x) {
                uint16_t v = s16[x];
                uint8_t a = (v & 0x8000) ? 0xFF : 0x00;
                uint8_t r = static_cast<uint8_t>(((v >> 10) & 0x1F) * 255 / 31);
                uint8_t g = static_cast<uint8_t>(((v >> 5)  & 0x1F) * 255 / 31);
                uint8_t b = static_cast<uint8_t>((v & 0x1F) * 255 / 31);
                out[x * 4 + 0] = b; out[x * 4 + 1] = g; out[x * 4 + 2] = r; out[x * 4 + 3] = a;
            }
            break;
        }
        case RHIFormat::A4R4G4B4_Expand: {
            const auto* s16 = reinterpret_cast<const uint16_t*>(row);
            for (uint32_t x = 0; x < w; ++x) {
                uint16_t v = s16[x];
                uint8_t a = static_cast<uint8_t>(((v >> 12) & 0xF) * 17);
                uint8_t r = static_cast<uint8_t>(((v >> 8)  & 0xF) * 17);
                uint8_t g = static_cast<uint8_t>(((v >> 4)  & 0xF) * 17);
                uint8_t b = static_cast<uint8_t>((v & 0xF) * 17);
                out[x * 4 + 0] = b; out[x * 4 + 1] = g; out[x * 4 + 2] = r; out[x * 4 + 3] = a;
            }
            break;
        }
        case RHIFormat::L8_Expand:
            for (uint32_t x = 0; x < w; ++x) {
                uint8_t l = row[x];
                out[x * 4 + 0] = l; out[x * 4 + 1] = l; out[x * 4 + 2] = l; out[x * 4 + 3] = 0xFF;
            }
            break;
        case RHIFormat::A8L8_Expand:
            for (uint32_t x = 0; x < w; ++x) {
                uint8_t l = row[x * 2 + 0];
                uint8_t a = row[x * 2 + 1];
                out[x * 4 + 0] = l; out[x * 4 + 1] = l; out[x * 4 + 2] = l; out[x * 4 + 3] = a;
            }
            break;
        case RHIFormat::A8_Expand:
            for (uint32_t x = 0; x < w; ++x) {
                out[x * 4 + 0] = 0xFF; out[x * 4 + 1] = 0xFF; out[x * 4 + 2] = 0xFF; out[x * 4 + 3] = row[x];
            }
            break;
        default:
            std::memcpy(out, row, static_cast<size_t>(w) * 4);
            break;
        }
    }
}

uint32_t AlignUp(uint32_t value, uint32_t alignment) {
    return (value + alignment - 1u) & ~(alignment - 1u);
}

Float4 ExtractCameraWorldPos(const Matrix4x4& view) {
    const float tx = view.m[3][0];
    const float ty = view.m[3][1];
    const float tz = view.m[3][2];
    return {
        -(tx * view.m[0][0] + ty * view.m[0][1] + tz * view.m[0][2]),
        -(tx * view.m[1][0] + ty * view.m[1][1] + tz * view.m[1][2]),
        -(tx * view.m[2][0] + ty * view.m[2][1] + tz * view.m[2][2]),
        1.0f
    };
}

Float4 MulPointWorld(float x, float y, float z, const Matrix4x4& w) {
    return {
        x * w.m[0][0] + y * w.m[1][0] + z * w.m[2][0] + w.m[3][0],
        x * w.m[0][1] + y * w.m[1][1] + z * w.m[2][1] + w.m[3][1],
        x * w.m[0][2] + y * w.m[1][2] + z * w.m[2][2] + w.m[3][2],
        1.0f
    };
}

int32_t GetDiffuseOffsetForFVF(uint32_t fvf) {
    if ((fvf & D3DFVF_DIFFUSE) == 0) return -1;
    const uint32_t posMask = fvf & D3DFVF_POSITION_MASK;
    uint32_t off = 0;
    if (posMask == D3DFVF_XYZRHW) {
        off = 16;
    } else if (posMask == D3DFVF_XYZ) {
        off = 12;
    } else if (posMask >= D3DFVF_XYZB1 && posMask <= D3DFVF_XYZB5) {
        const uint32_t numWeights = ((posMask - D3DFVF_XYZB1) >> 1) + 1;
        off = 12 + numWeights * 4;
    } else {
        return -1;
    }
    if (fvf & D3DFVF_NORMAL) off += 12;
    if (fvf & D3DFVF_PSIZE) off += 4;
    return static_cast<int32_t>(off);
}

void UnpackRGB565(uint16_t c, float& r, float& g, float& b) {
    r = static_cast<float>((c >> 11) & 0x1F) / 31.0f;
    g = static_cast<float>((c >> 5) & 0x3F) / 63.0f;
    b = static_cast<float>(c & 0x1F) / 31.0f;
}

Float4 ComputeAverageTextureColor(RHIFormat fmt, uint32_t w, uint32_t h, const uint8_t* ptr, uint32_t pitch) {
    if (!ptr || w == 0 || h == 0 || pitch == 0 || fmt == RHIFormat::BC7_UNorm) {
        return {0.65f, 0.65f, 0.70f, 1.0f};
    }

    double sumR = 0.0, sumG = 0.0, sumB = 0.0;
    uint32_t count = 0;

    if (!IsCompressedFormat(fmt)) {
        const uint32_t stepX = std::max(1u, w / 16u);
        const uint32_t stepY = std::max(1u, h / 16u);
        for (uint32_t y = 0; y < h; y += stepY) {
            const uint8_t* row = ptr + static_cast<size_t>(y) * pitch;
            for (uint32_t x = 0; x < w; x += stepX) {
                const uint8_t* px = row + static_cast<size_t>(x) * 4u;
                sumB += px[0] / 255.0;
                sumG += px[1] / 255.0;
                sumR += px[2] / 255.0;
                ++count;
            }
        }
    } else {
        const uint32_t bxCount = std::max(1u, (w + 3u) / 4u);
        const uint32_t byCount = std::max(1u, (h + 3u) / 4u);
        const uint32_t blockBytes = (fmt == RHIFormat::BC1_UNorm) ? 8u : 16u;
        const uint32_t colorOff = (fmt == RHIFormat::BC1_UNorm) ? 0u : 8u;
        const uint32_t stepBX = std::max(1u, bxCount / 8u);
        const uint32_t stepBY = std::max(1u, byCount / 8u);
        for (uint32_t by = 0; by < byCount; by += stepBY) {
            const uint8_t* row = ptr + static_cast<size_t>(by) * pitch;
            for (uint32_t bx = 0; bx < bxCount; bx += stepBX) {
                const uint8_t* blk = row + static_cast<size_t>(bx) * blockBytes + colorOff;
                uint16_t c0 = 0, c1 = 0;
                std::memcpy(&c0, blk, 2);
                std::memcpy(&c1, blk + 2, 2);
                float r0, g0, b0, r1, g1, b1;
                UnpackRGB565(c0, r0, g0, b0);
                UnpackRGB565(c1, r1, g1, b1);
                sumR += 0.5 * (r0 + r1);
                sumG += 0.5 * (g0 + g1);
                sumB += 0.5 * (b0 + b1);
                ++count;
            }
        }
    }

    if (count == 0) {
        return {0.65f, 0.65f, 0.70f, 1.0f};
    }
    return {
        static_cast<float>(sumR / count),
        static_cast<float>(sumG / count),
        static_cast<float>(sumB / count),
        1.0f
    };
}

void ClassifyTextureName(const std::string& name, bool& outIsTacticalUI, bool& outIsLightEmitter) {
    outIsTacticalUI = false;
    outIsLightEmitter = false;
    if (name.empty()) return;

    std::string lower = name;
    for (char& c : lower) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }

    static constexpr const char* kTacticalUIKeywords[] = {
        "ship_selection", "selection_mark", "select", "waypoint", "radar",
        "white_circle", "hline", "nav_", "interface", "cursor", "gui",
        "font", "lensflare", "planetglow", "sky_stars", "sun.dds"
    };
    for (const char* kw : kTacticalUIKeywords) {
        if (lower.find(kw) != std::string::npos) {
            outIsTacticalUI = true;
            return;
        }
    }

    static constexpr const char* kLightEmitterKeywords[] = {
        "laser", "plasma", "explos", "fire", "spark", "engine", "flare",
        "glow", "beam", "shield", "portal_glow", "portal_circle", "rocket",
        "flash", "bolt", "muzzle", "aura"
    };
    for (const char* kw : kLightEmitterKeywords) {
        if (lower.find(kw) != std::string::npos) {
            outIsLightEmitter = true;
            return;
        }
    }
}

} // namespace

DX12Backend::~DX12Backend() {
    Shutdown();
}

D3D12_CPU_DESCRIPTOR_HANDLE DX12Backend::GetRtvCpu(uint32_t slot) const {
    D3D12_CPU_DESCRIPTOR_HANDLE h = m_rtvHeap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(slot) * m_rtvDescInc;
    return h;
}

D3D12_CPU_DESCRIPTOR_HANDLE DX12Backend::GetDsvCpu(uint32_t slot) const {
    D3D12_CPU_DESCRIPTOR_HANDLE h = m_dsvHeap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(slot) * m_dsvDescInc;
    return h;
}

D3D12_CPU_DESCRIPTOR_HANDLE DX12Backend::GetSrvCpu(uint32_t slot) const {
    D3D12_CPU_DESCRIPTOR_HANDLE h = m_srvHeap->GetCPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<SIZE_T>(slot) * m_srvDescInc;
    return h;
}

D3D12_GPU_DESCRIPTOR_HANDLE DX12Backend::GetSrvGpu(uint32_t slot) const {
    D3D12_GPU_DESCRIPTOR_HANDLE h = m_srvHeap->GetGPUDescriptorHandleForHeapStart();
    h.ptr += static_cast<UINT64>(slot) * m_srvDescInc;
    return h;
}

void DX12Backend::WaitForFenceValue(uint64_t value) {
    if (!m_fence || value == 0) return;
    if (m_fence->GetCompletedValue() < value) {
        m_fence->SetEventOnCompletion(value, m_fenceEvent);
        WaitForSingleObject(m_fenceEvent, INFINITE);
    }
}

void DX12Backend::WaitForGpu() {
    if (!m_cmdQueue || !m_fence) return;
    const uint64_t sig = ++m_fenceValue;
    if (SUCCEEDED(m_cmdQueue->Signal(m_fence.Get(), sig))) {
        WaitForFenceValue(sig);
    }
    RetireDeferredResources();
}

void DX12Backend::RetireDeferredResources() {
    if (!m_fence) return;
    const uint64_t completed = m_fence->GetCompletedValue();
    std::vector<uint32_t> recycledSlots;
    while (!m_deferredReleases.empty() && m_deferredReleases.front().fenceValue <= completed) {
        if (m_deferredReleases.front().freeSrvSlot >= static_cast<int32_t>(kFirstTexSrvSlot)) {
            recycledSlots.push_back(static_cast<uint32_t>(m_deferredReleases.front().freeSrvSlot));
        }
        m_deferredReleases.pop_front();
    }
    if (!recycledSlots.empty()) {
        std::lock_guard<std::mutex> lock(m_texMutex);
        for (uint32_t s : recycledSlots) {
            m_freeSrvSlots.push_back(s);
        }
    }
    m_rt.RetireDeferred(completed);
}

void DX12Backend::EnsureCommandListOpen() {
    if (m_cmdListOpen || !m_cmdList) return;
    auto& fc = m_frames[m_frameIdx];
    WaitForFenceValue(fc.fenceValue);
    RetireDeferredResources();
    fc.cmdAlloc->Reset();
    fc.uploadOffset = 0;
    m_cmdList->Reset(fc.cmdAlloc.Get(), nullptr);
    m_cmdListOpen = true;
}

void DX12Backend::FlushUploadCommands() {
    if (!m_cmdListOpen || !m_cmdList || !m_cmdQueue || m_flushingUpload) return;
    m_flushingUpload = true;
    FlushQueuedDraws(true);
    if (m_midFrameFlushCount < 5u) {
        ++m_midFrameFlushCount;
        SW_LOG_INFO("DX12Backend: mid-frame upload ring flush #%u triggered (%u MB exhausted)",
                    m_midFrameFlushCount, kUploadRingSize / (1024u * 1024u));
    }
    m_cmdList->Close();
    m_cmdListOpen = false;
    ID3D12CommandList* lists[] = { m_cmdList.Get() };
    m_cmdQueue->ExecuteCommandLists(1, lists);
    WaitForGpu();

    auto& fc = m_frames[m_frameIdx];
    fc.cmdAlloc->Reset();
    fc.uploadOffset = 0;
    ++m_uploadEpoch;
    m_cmdList->Reset(fc.cmdAlloc.Get(), nullptr);
    m_cmdListOpen = true;
    m_flushingUpload = false;
}

bool DX12Backend::EnsureUploadSpace(uint32_t neededBytes) {
    if (neededBytes == 0) return true;
    if (neededBytes > kUploadRingSize) return false;
    EnsureCommandListOpen();
    const uint32_t alignedOff = AlignUp(m_frames[m_frameIdx].uploadOffset, D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    if (alignedOff + neededBytes > kUploadRingSize) {
        FlushUploadCommands();
    }
    return true;
}

DX12Backend::UploadAllocation DX12Backend::AllocateUpload(uint32_t sizeBytes, uint32_t alignment) {
    UploadAllocation out{};
    if (sizeBytes == 0 || sizeBytes > kUploadRingSize) {
        return out;
    }
    EnsureCommandListOpen();
    auto& fc = m_frames[m_frameIdx];
    uint32_t alignedOff = AlignUp(fc.uploadOffset, std::max(1u, alignment));
    if (alignedOff + sizeBytes > kUploadRingSize) {
        FlushUploadCommands();
        alignedOff = 0;
    }
    out.cpu = fc.uploadCpu + alignedOff;
    out.gpuVA = fc.uploadRing->GetGPUVirtualAddress() + alignedOff;
    out.resource = fc.uploadRing.Get();
    out.offset = alignedOff;
    fc.uploadOffset = alignedOff + sizeBytes;
    return out;
}

void DX12Backend::TransitionResource(ID3D12Resource* res, D3D12_RESOURCE_STATES& curState, D3D12_RESOURCE_STATES newState) {
    if (!res || curState == newState) return;
    EnsureCommandListOpen();
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = res;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = curState;
    b.Transition.StateAfter = newState;
    m_cmdList->ResourceBarrier(1, &b);
    curState = newState;
}

void DX12Backend::ApplyWindowMode(HWND hwnd, uint32_t width, uint32_t height, bool windowed, bool preservePos) {
    if (!hwnd) return;
    if (!windowed) {
        HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoA(mon, &mi);
        const int monX = mi.rcMonitor.left;
        const int monY = mi.rcMonitor.top;
        const int monW = mi.rcMonitor.right - mi.rcMonitor.left;
        const int monH = mi.rcMonitor.bottom - mi.rcMonitor.top;

        LONG style = GetWindowLongA(hwnd, GWL_STYLE);
        style &= ~(WS_CAPTION | WS_THICKFRAME | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_SYSMENU | WS_BORDER | WS_DLGFRAME);
        style |= WS_POPUP | WS_VISIBLE;
        SetWindowLongA(hwnd, GWL_STYLE, style);

        LONG exStyle = GetWindowLongA(hwnd, GWL_EXSTYLE);
        exStyle &= ~(WS_EX_WINDOWEDGE | WS_EX_CLIENTEDGE | WS_EX_DLGMODALFRAME);
        SetWindowLongA(hwnd, GWL_EXSTYLE, exStyle);

        SetWindowPos(hwnd, HWND_TOP, monX, monY, monW, monH,
                     SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
        SW_LOG_INFO("DX12 Applied Borderless Fullscreen window at (%d,%d) %dx%d (render=%ux%u)",
                    monX, monY, monW, monH, width, height);
        return;
    }

    RECT rc{0, 0, static_cast<LONG>(width), static_cast<LONG>(height)};
    LONG style = GetWindowLongA(hwnd, GWL_STYLE);
    style &= ~WS_POPUP;
    style |= WS_OVERLAPPEDWINDOW | WS_VISIBLE;
    SetWindowLongA(hwnd, GWL_STYLE, style);

    AdjustWindowRect(&rc, style, FALSE);
    const int winW = rc.right - rc.left;
    const int winH = rc.bottom - rc.top;

    if (preservePos) {
        SetWindowPos(hwnd, HWND_NOTOPMOST, 0, 0, winW, winH,
                     SWP_NOMOVE | SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
        SW_LOG_INFO("DX12 Preserved Windowed position on resize window=%dx%d (render=%ux%u)",
                    winW, winH, width, height);
        return;
    }

    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    int posX = 0;
    int posY = 0;
    if (GetMonitorInfoA(mon, &mi)) {
        const int workW = mi.rcWork.right - mi.rcWork.left;
        const int workH = mi.rcWork.bottom - mi.rcWork.top;
        posX = mi.rcWork.left + std::max(0, (workW - winW) / 2);
        posY = mi.rcWork.top + std::max(0, (workH - winH) / 2);
    }

    SetWindowPos(hwnd, HWND_NOTOPMOST, posX, posY, winW, winH,
                 SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_SHOWWINDOW);
    SW_LOG_INFO("DX12 Applied Windowed mode at (%d,%d) window=%dx%d (render=%ux%u)",
                posX, posY, winW, winH, width, height);
}

bool DX12Backend::Init(HWND hwnd, uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight, bool windowed) {
    return InitCommon(hwnd, width, height, virtualWidth, virtualHeight,
                      windowed, false, Config::Get().dllDirectory, nullptr);
}

bool DX12Backend::InitHeadless(uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight,
                               const std::string& compilerDir, HANDLE clientProcessHandle) {
    return InitCommon(nullptr, width, height, virtualWidth, virtualHeight,
                      false, true, compilerDir, clientProcessHandle);
}

bool DX12Backend::InitCommon(HWND hwnd, uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight,
                             bool windowed, bool headless, const std::string& compilerDir, HANDLE clientProcessHandle) {
    m_hwnd = hwnd;
    m_headless = headless;
    m_clientProcess = clientProcessHandle;
    m_width = width > 0 ? width : 1280;
    m_height = height > 0 ? height : 720;
    m_virtualWidth = virtualWidth > 0 ? virtualWidth : m_width;
    m_virtualHeight = virtualHeight > 0 ? virtualHeight : m_height;
    m_windowed = windowed;
    m_stats.virtualWidth = m_virtualWidth;
    m_stats.virtualHeight = m_virtualHeight;
    m_stats.borderless = !windowed;

    const auto& cfg = Config::Get();
    m_overrides.vsync = cfg.vsync;
    m_overrides.forceAnisotropy = cfg.forceAnisotropy;
    m_overrides.msaaSamples = cfg.msaaSamples;
    m_requestedMsaaSamples = cfg.msaaSamples;
    m_overrides.hdrBloomEnabled = cfg.hdrBloomEnabled;
    m_overrides.toneMapMode = cfg.toneMapMode;
    m_overrides.bloomIntensity = cfg.bloomIntensity;
    m_overrides.bloomThreshold = cfg.bloomThreshold;
    m_overrides.bloomKnee = cfg.bloomKnee;
    m_overrides.additiveHdrBoost = cfg.additiveHdrBoost;
    m_overrides.exposure = cfg.exposure;
    m_overrides.perPixelLighting = cfg.perPixelLighting;
    m_overrides.specularStrength = cfg.specularStrength;
    m_overrides.specularPower = cfg.specularPower;
    m_overrides.rimStrength = cfg.rimStrength;
    m_overrides.rimPower = cfg.rimPower;
    m_overrides.microBumpStrength = cfg.microBumpStrength;

    m_overrides.rtEnabled            = cfg.rtEnabled;
    m_overrides.rtShadows            = cfg.rtShadows;
    m_overrides.rtAO                 = cfg.rtAO;
    m_overrides.rtReflections        = cfg.rtReflections;
    m_overrides.rtDynamicLights      = cfg.rtDynamicLights;
    m_overrides.rtShadowSamples      = cfg.rtShadowSamples;
    m_overrides.rtAOSamples          = cfg.rtAOSamples;
    m_overrides.rtShadowStrength     = cfg.rtShadowStrength;
    m_overrides.rtShadowSoftness     = cfg.rtShadowSoftness;
    m_overrides.rtAOStrength         = cfg.rtAOStrength;
    m_overrides.rtAORadius           = cfg.rtAORadius;
    m_overrides.rtReflectionStrength = cfg.rtReflectionStrength;
    m_overrides.rtDynLightStrength   = cfg.rtDynLightStrength;

    m_dxgiMod  = LoadSystemDLL("dxgi.dll");
    m_d3d12Mod = LoadSystemDLL("d3d12.dll");
    if (!m_dxgiMod || !m_d3d12Mod) {
        SW_LOG_ERROR("DX12Backend: failed to load system dxgi.dll or d3d12.dll");
        return false;
    }

    using PFN_CreateDXGIFactory2 = HRESULT(WINAPI*)(UINT, REFIID, void**);
    using PFN_CreateDXGIFactory1 = HRESULT(WINAPI*)(REFIID, void**);
    auto fnCreateFactory2 = reinterpret_cast<PFN_CreateDXGIFactory2>(GetProcAddress(m_dxgiMod, "CreateDXGIFactory2"));
    auto fnCreateFactory1 = reinterpret_cast<PFN_CreateDXGIFactory1>(GetProcAddress(m_dxgiMod, "CreateDXGIFactory1"));
    auto fnCreateDevice12 = reinterpret_cast<PFN_D3D12_CREATE_DEVICE>(GetProcAddress(m_d3d12Mod, "D3D12CreateDevice"));
    if (!fnCreateDevice12 || (!fnCreateFactory2 && !fnCreateFactory1)) {
        SW_LOG_ERROR("DX12Backend: missing DXGI/D3D12 entry points");
        return false;
    }

    HRESULT hr = E_FAIL;
    if (fnCreateFactory2) {
        hr = fnCreateFactory2(0, __uuidof(IDXGIFactory4), reinterpret_cast<void**>(m_factory.GetAddressOf()));
    } else if (fnCreateFactory1) {
        hr = fnCreateFactory1(__uuidof(IDXGIFactory4), reinterpret_cast<void**>(m_factory.GetAddressOf()));
    }
    if (FAILED(hr) || !m_factory) {
        SW_LOG_ERROR("DX12Backend: CreateDXGIFactory4 failed (0x%08X)", hr);
        return false;
    }

    hr = fnCreateDevice12(nullptr, D3D_FEATURE_LEVEL_11_0, __uuidof(ID3D12Device),
                          reinterpret_cast<void**>(m_device.GetAddressOf()));
    if (FAILED(hr) || !m_device) {
        SW_LOG_ERROR("DX12Backend: D3D12CreateDevice failed (0x%08X)", hr);
        return false;
    }

    // Detect DXR Ray Tracing support
    m_dxrTier = 0;
    D3D12_FEATURE_DATA_D3D12_OPTIONS5 opts5{};
    if (SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &opts5, sizeof(opts5)))) {
        if (opts5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1) {
            m_dxrTier = 2;
        } else if (opts5.RaytracingTier >= D3D12_RAYTRACING_TIER_1_0) {
            m_dxrTier = 1;
        }
    }
    if (m_headless) {
        m_backendName = (m_dxrTier >= 2) ? "Direct3D 12 x64 Bridge (DXR 1.1)"
                      : (m_dxrTier == 1) ? "Direct3D 12 x64 Bridge (DXR 1.0)"
                                         : "Direct3D 12 x64 Bridge (No DXR)";
    } else {
        m_backendName = (m_dxrTier >= 2) ? "Direct3D 12 (RHI, DXR 1.1)"
                      : (m_dxrTier == 1) ? "Direct3D 12 (RHI, DXR 1.0)"
                                         : "Direct3D 12 (RHI)";
    }
    SW_LOG_INFO("DX12Backend: device created (%s, RaytracingTier=%d)",
                m_backendName.c_str(), static_cast<int>(opts5.RaytracingTier));

    Microsoft::WRL::ComPtr<IDXGIFactory5> factory5;
    if (SUCCEEDED(m_factory.As(&factory5))) {
        BOOL tearing = FALSE;
        if (SUCCEEDED(factory5->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &tearing, sizeof(tearing)))) {
            m_allowTearing = (tearing == TRUE);
        }
    }

    D3D12_COMMAND_QUEUE_DESC qd{};
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    hr = m_device->CreateCommandQueue(&qd, __uuidof(ID3D12CommandQueue),
                                      reinterpret_cast<void**>(m_cmdQueue.GetAddressOf()));
    if (FAILED(hr)) {
        SW_LOG_ERROR("DX12Backend: CreateCommandQueue failed (0x%08X)", hr);
        return false;
    }

    // Create descriptor heaps
    auto makeHeap = [&](D3D12_DESCRIPTOR_HEAP_TYPE type, UINT num, bool shaderVisible,
                        Microsoft::WRL::ComPtr<ID3D12DescriptorHeap>& outHeap) -> bool {
        D3D12_DESCRIPTOR_HEAP_DESC hd{};
        hd.Type = type;
        hd.NumDescriptors = num;
        hd.Flags = shaderVisible ? D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE : D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
        HRESULT h = m_device->CreateDescriptorHeap(&hd, __uuidof(ID3D12DescriptorHeap),
                                                   reinterpret_cast<void**>(outHeap.GetAddressOf()));
        return SUCCEEDED(h);
    };

    if (!makeHeap(D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kMaxRtvSlots, false, m_rtvHeap) ||
        !makeHeap(D3D12_DESCRIPTOR_HEAP_TYPE_DSV, kMaxDsvSlots, false, m_dsvHeap) ||
        !makeHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, kMaxSrvSlots, true, m_srvHeap) ||
        !makeHeap(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER, DX12Pipeline::kMaxSamplers, true, m_samplerHeap)) {
        SW_LOG_ERROR("DX12Backend: CreateDescriptorHeap failed");
        return false;
    }

    m_rtvDescInc     = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    m_dsvDescInc     = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    m_srvDescInc     = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    m_samplerDescInc = m_device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_SAMPLER);

    // Populate free list for game texture SRVs [kFirstTexSrvSlot .. kMaxSrvSlots - 1]
    m_freeSrvSlots.reserve(kMaxSrvSlots - kFirstTexSrvSlot);
    for (uint32_t s = kMaxSrvSlots; s > kFirstTexSrvSlot; --s) {
        m_freeSrvSlots.push_back(s - 1);
    }

    // Per-frame command allocators + 32 MB upload ring buffers
    for (uint32_t i = 0; i < kFrameCount; ++i) {
        if (FAILED(m_device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                    __uuidof(ID3D12CommandAllocator),
                                                    reinterpret_cast<void**>(m_frames[i].cmdAlloc.GetAddressOf())))) {
            SW_LOG_ERROR("DX12Backend: CreateCommandAllocator(%u) failed", i);
            return false;
        }

        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_UPLOAD;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = kUploadRingSize;
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        if (FAILED(m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                     D3D12_RESOURCE_STATE_GENERIC_READ, nullptr,
                                                     __uuidof(ID3D12Resource),
                                                     reinterpret_cast<void**>(m_frames[i].uploadRing.GetAddressOf())))) {
            SW_LOG_ERROR("DX12Backend: CreateCommittedResource(uploadRing %u) failed", i);
            return false;
        }

        D3D12_RANGE rr{0, 0};
        if (FAILED(m_frames[i].uploadRing->Map(0, &rr, reinterpret_cast<void**>(&m_frames[i].uploadCpu)))) {
            SW_LOG_ERROR("DX12Backend: uploadRing Map(%u) failed", i);
            return false;
        }
    }

    hr = m_device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, m_frames[0].cmdAlloc.Get(),
                                     nullptr, __uuidof(ID3D12GraphicsCommandList),
                                     reinterpret_cast<void**>(m_cmdList.GetAddressOf()));
    if (FAILED(hr)) {
        SW_LOG_ERROR("DX12Backend: CreateCommandList failed (0x%08X)", hr);
        return false;
    }
    m_cmdListOpen = true;

    hr = m_device->CreateFence(0, D3D12_FENCE_FLAG_NONE, __uuidof(ID3D12Fence),
                               reinterpret_cast<void**>(m_fence.GetAddressOf()));
    if (FAILED(hr)) {
        SW_LOG_ERROR("DX12Backend: CreateFence failed (0x%08X)", hr);
        return false;
    }
    m_fenceEvent = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    if (!m_fenceEvent) {
        SW_LOG_ERROR("DX12Backend: CreateEventA failed");
        return false;
    }

    if (!m_headless) {
        ApplyWindowMode(m_hwnd, m_width, m_height, m_windowed);

        DXGI_SWAP_CHAIN_DESC1 scd{};
        scd.Width = m_width;
        scd.Height = m_height;
        scd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        scd.SampleDesc.Count = 1;
        scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        scd.BufferCount = kFrameCount;
        scd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        scd.Scaling = DXGI_SCALING_STRETCH;
        scd.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
        scd.Flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;

        Microsoft::WRL::ComPtr<IDXGISwapChain1> swap1;
        hr = m_factory->CreateSwapChainForHwnd(m_cmdQueue.Get(), m_hwnd, &scd, nullptr, nullptr, &swap1);
        if (FAILED(hr) || FAILED(swap1.As(&m_swapChain))) {
            SW_LOG_ERROR("DX12Backend: CreateSwapChainForHwnd failed (0x%08X)", hr);
            return false;
        }
        m_factory->MakeWindowAssociation(m_hwnd, DXGI_MWA_NO_ALT_ENTER);
    } else {
        if (!CreateSharedFence()) {
            return false;
        }
    }

    m_compiler.Init(compilerDir);

    bool enableDxr = false;
    if (m_dxrTier >= 2 && m_compiler.HasDXC()) {
        enableDxr = m_rt.Init(m_device.Get(), m_cmdList.Get());
    }

    const std::string resolvedShader = cfg.ResolvePath(cfg.shaderPath);
    if (!m_pipeline.Init(m_device.Get(), m_d3d12Mod, m_compiler, m_samplerHeap.Get(), m_samplerDescInc, resolvedShader, enableDxr)) {
        return false;
    }
    if (enableDxr && !m_pipeline.IsDxrEnabled()) {
        m_rt.Shutdown();
    }
    m_stats.dxrTier = m_rt.IsReady() ? m_dxrTier : 0u;

    const std::string resolvedPostShader = cfg.ResolvePath(cfg.postShaderPath);
    if (!m_postProcess.Init(m_device.Get(), m_d3d12Mod, m_compiler,
                            m_rtvHeap.Get(), 4, m_rtvDescInc,
                            m_srvHeap.Get(), kSlotBloomBase, m_srvDescInc,
                            DXGI_FORMAT_B8G8R8A8_UNORM, resolvedPostShader)) {
        SW_LOG_ERROR("DX12PostProcess init failed; continuing without HDR/Bloom");
    }

    if (!CreateDefaultWhiteTexture()) {
        return false;
    }

    if (!CreateSwapChainResources(m_width, m_height)) {
        return false;
    }

    m_lastFrameTime = std::chrono::steady_clock::now();
    const float uiScale = static_cast<float>(m_height) / static_cast<float>(std::max(1u, m_virtualHeight));
    SW_LOG_INFO("DX12Backend ready (headless=%d, render=%ux%u, virtual=%ux%u, scale=%.2fx, msaa=%ux, tearing=%d, borderless=%d)",
                m_headless ? 1 : 0, m_width, m_height, m_virtualWidth, m_virtualHeight, uiScale, m_msaaSamples,
                m_allowTearing ? 1 : 0, !m_windowed ? 1 : 0);
    return true;
}

bool DX12Backend::CreateSharedFence() {
    if (!m_device || !m_clientProcess) return false;
    HRESULT hr = m_device->CreateFence(0, D3D12_FENCE_FLAG_SHARED, __uuidof(ID3D12Fence),
                                       reinterpret_cast<void**>(m_sharedFence.GetAddressOf()));
    if (FAILED(hr) || !m_sharedFence) {
        SW_LOG_ERROR("DX12Backend: CreateFence(SHARED) failed (0x%08X)", hr);
        return false;
    }

    HANDLE hostHandle = nullptr;
    hr = m_device->CreateSharedHandle(m_sharedFence.Get(), nullptr, GENERIC_ALL, nullptr, &hostHandle);
    if (FAILED(hr) || !hostHandle) {
        SW_LOG_ERROR("DX12Backend: CreateSharedHandle(fence) failed (0x%08X)", hr);
        return false;
    }

    HANDLE clientHandle = nullptr;
    const BOOL dupOk = DuplicateHandle(GetCurrentProcess(), hostHandle,
                                       m_clientProcess, &clientHandle,
                                       0, FALSE, DUPLICATE_SAME_ACCESS | DUPLICATE_CLOSE_SOURCE);
    if (!dupOk || !clientHandle) {
        SW_LOG_ERROR("DX12Backend: DuplicateHandle(fence) failed (%lu)", GetLastError());
        return false;
    }

    m_clientSharedFenceHandle = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(clientHandle));
    SW_LOG_INFO("DX12Backend: Shared fence duplicated to client (clientHandle=0x%llX)",
                static_cast<unsigned long long>(m_clientSharedFenceHandle));
    return true;
}

bool DX12Backend::CreateSharedOutputTarget(uint32_t width, uint32_t height) {
    if (!m_device || !m_clientProcess || width == 0 || height == 0) return false;

    m_sharedOutputTex.Reset();
    m_clientSharedTexHandle = 0;

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = width;
    rd.Height = height;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    rd.SampleDesc.Count = 1;
    rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET | D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;

    m_sharedOutputState = D3D12_RESOURCE_STATE_COMMON;
    HRESULT hr = m_device->CreateCommittedResource(
        &hp, D3D12_HEAP_FLAG_SHARED, &rd, m_sharedOutputState, nullptr,
        __uuidof(ID3D12Resource), reinterpret_cast<void**>(m_sharedOutputTex.GetAddressOf()));
    if (FAILED(hr) || !m_sharedOutputTex) {
        SW_LOG_ERROR("DX12Backend: CreateCommittedResource(sharedOutput %ux%u) failed (0x%08X)", width, height, hr);
        return false;
    }

    m_device->CreateRenderTargetView(m_sharedOutputTex.Get(), nullptr, GetRtvCpu(0));

    HANDLE hostHandle = nullptr;
    hr = m_device->CreateSharedHandle(m_sharedOutputTex.Get(), nullptr, GENERIC_ALL, nullptr, &hostHandle);
    if (FAILED(hr) || !hostHandle) {
        SW_LOG_ERROR("DX12Backend: CreateSharedHandle(outputTex) failed (0x%08X)", hr);
        return false;
    }

    HANDLE clientHandle = nullptr;
    const BOOL dupOk = DuplicateHandle(GetCurrentProcess(), hostHandle,
                                       m_clientProcess, &clientHandle,
                                       0, FALSE, DUPLICATE_SAME_ACCESS | DUPLICATE_CLOSE_SOURCE);
    if (!dupOk || !clientHandle) {
        SW_LOG_ERROR("DX12Backend: DuplicateHandle(outputTex) failed (%lu)", GetLastError());
        return false;
    }

    m_clientSharedTexHandle = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(clientHandle));
    ++m_sharedTargetGeneration;
    SW_LOG_INFO("DX12Backend: Shared output target created (%ux%u, gen=%llu, clientHandle=0x%llX)",
                width, height, static_cast<unsigned long long>(m_sharedTargetGeneration),
                static_cast<unsigned long long>(m_clientSharedTexHandle));
    return true;
}

bool DX12Backend::CreateDefaultWhiteTexture() {
    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = 1;
    rd.Height = 1;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = 1;
    rd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    rd.SampleDesc.Count = 1;

    HRESULT hr = m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd,
                                                   D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                   __uuidof(ID3D12Resource),
                                                   reinterpret_cast<void**>(m_whiteTex.GetAddressOf()));
    if (FAILED(hr) || !m_whiteTex) {
        return false;
    }

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT numRows = 0;
    UINT64 rowSize = 0, totalBytes = 0;
    m_device->GetCopyableFootprints(&rd, 0, 1, 0, &fp, &numRows, &rowSize, &totalBytes);

    auto alloc = AllocateUpload(static_cast<uint32_t>(totalBytes), D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    if (!alloc.cpu) return false;
    const uint32_t white = 0xFFFFFFFFu;
    std::memcpy(alloc.cpu, &white, sizeof(white));

    D3D12_TEXTURE_COPY_LOCATION dst{};
    dst.pResource = m_whiteTex.Get();
    dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
    dst.SubresourceIndex = 0;

    D3D12_TEXTURE_COPY_LOCATION src{};
    src.pResource = alloc.resource;
    src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
    src.PlacedFootprint = fp;
    src.PlacedFootprint.Offset += alloc.offset;

    m_cmdList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);

    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = m_whiteTex.Get();
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = D3D12_RESOURCE_STATE_COPY_DEST;
    b.Transition.StateAfter = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    m_cmdList->ResourceBarrier(1, &b);

    m_device->CreateShaderResourceView(m_whiteTex.Get(), nullptr, GetSrvCpu(kSlotWhiteTex));
    return true;
}

uint32_t DX12Backend::ResolveSupportedMSAA(uint32_t requested) const {
    if (!m_device || !m_postProcess.IsReady() || requested <= 1) {
        return 1;
    }
    static constexpr uint32_t kCandidates[] = { 8, 4, 2 };
    for (uint32_t s : kCandidates) {
        if (s > requested) continue;
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS hdrQ{ DXGI_FORMAT_R16G16B16A16_FLOAT, s, D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0 };
        D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS dsvQ{ DXGI_FORMAT_D24_UNORM_S8_UINT, s, D3D12_MULTISAMPLE_QUALITY_LEVELS_FLAG_NONE, 0 };
        if (SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &hdrQ, sizeof(hdrQ))) && hdrQ.NumQualityLevels > 0 &&
            SUCCEEDED(m_device->CheckFeatureSupport(D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &dsvQ, sizeof(dsvQ))) && dsvQ.NumQualityLevels > 0) {
            return s;
        }
    }
    return 1;
}

void DX12Backend::CreateBackBufferRTVs() {
    for (uint32_t i = 0; i < kFrameCount; ++i) {
        m_backBuffers[i].Reset();
        m_backBufferStates[i] = D3D12_RESOURCE_STATE_PRESENT;
        if (SUCCEEDED(m_swapChain->GetBuffer(i, __uuidof(ID3D12Resource),
                                             reinterpret_cast<void**>(m_backBuffers[i].GetAddressOf())))) {
            m_device->CreateRenderTargetView(m_backBuffers[i].Get(), nullptr, GetRtvCpu(i));
        }
    }
}

bool DX12Backend::RecreateSceneTargets(uint32_t width, uint32_t height) {
    if (!m_device || width == 0 || height == 0) return false;

    m_hdrMsaaTex.Reset();
    m_hdrTex.Reset();
    m_depthTex.Reset();

    m_requestedMsaaSamples = m_overrides.msaaSamples;
    m_msaaSamples = ResolveSupportedMSAA(m_requestedMsaaSamples);

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;

    // 1x resolved HDR target
    {
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        rd.Width = width;
        rd.Height = height;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        rd.SampleDesc.Count = 1;
        rd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

        D3D12_CLEAR_VALUE cv{};
        cv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;

        m_hdrState = (m_msaaSamples > 1) ? D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE : D3D12_RESOURCE_STATE_RENDER_TARGET;
        HRESULT hr = m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, m_hdrState, &cv,
                                                       __uuidof(ID3D12Resource),
                                                       reinterpret_cast<void**>(m_hdrTex.GetAddressOf()));
        if (FAILED(hr) || !m_hdrTex) {
            SW_LOG_ERROR("DX12Backend: failed creating RGBA16F HDR target (%ux%u, hr=0x%08X)", width, height, hr);
            return false;
        }
        m_device->CreateRenderTargetView(m_hdrTex.Get(), nullptr, GetRtvCpu(2));
        m_device->CreateShaderResourceView(m_hdrTex.Get(), nullptr, GetSrvCpu(kSlotHdrSrv));
    }

    if (m_msaaSamples > 1) {
        D3D12_RESOURCE_DESC msd{};
        msd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        msd.Width = width;
        msd.Height = height;
        msd.DepthOrArraySize = 1;
        msd.MipLevels = 1;
        msd.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;
        msd.SampleDesc.Count = m_msaaSamples;
        msd.SampleDesc.Quality = 0;
        msd.Flags = D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET;

        D3D12_CLEAR_VALUE cv{};
        cv.Format = DXGI_FORMAT_R16G16B16A16_FLOAT;

        m_hdrMsaaState = D3D12_RESOURCE_STATE_RENDER_TARGET;
        HRESULT hr = m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &msd, m_hdrMsaaState, &cv,
                                                       __uuidof(ID3D12Resource),
                                                       reinterpret_cast<void**>(m_hdrMsaaTex.GetAddressOf()));
        if (FAILED(hr) || !m_hdrMsaaTex) {
            SW_LOG_ERROR("DX12Backend: failed creating %ux MSAA HDR target (hr=0x%08X); falling back to 1x",
                         m_msaaSamples, hr);
            m_hdrMsaaTex.Reset();
            m_msaaSamples = 1;
        } else {
            m_device->CreateRenderTargetView(m_hdrMsaaTex.Get(), nullptr, GetRtvCpu(3));
        }
    }

    // Depth stencil target matching m_msaaSamples
    {
        D3D12_RESOURCE_DESC dd{};
        dd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        dd.Width = width;
        dd.Height = height;
        dd.DepthOrArraySize = 1;
        dd.MipLevels = 1;
        dd.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        dd.SampleDesc.Count = m_msaaSamples;
        dd.SampleDesc.Quality = 0;
        dd.Flags = D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL;

        D3D12_CLEAR_VALUE cv{};
        cv.Format = DXGI_FORMAT_D24_UNORM_S8_UINT;
        cv.DepthStencil.Depth = 1.0f;

        HRESULT hr = m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &dd,
                                                       D3D12_RESOURCE_STATE_DEPTH_WRITE, &cv,
                                                       __uuidof(ID3D12Resource),
                                                       reinterpret_cast<void**>(m_depthTex.GetAddressOf()));
        if (FAILED(hr) || !m_depthTex) {
            SW_LOG_ERROR("DX12Backend: failed creating DSV (%ux%u msaa=%ux hr=0x%08X)", width, height, m_msaaSamples, hr);
            return false;
        }
        m_device->CreateDepthStencilView(m_depthTex.Get(), nullptr, GetDsvCpu(0));
    }

    m_stats.msaaSamples = m_msaaSamples;
    SW_LOG_INFO("DX12 Scene targets created (%ux%u, HDR=RGBA16F, MSAA=%ux)", width, height, m_msaaSamples);
    return true;
}

bool DX12Backend::CreateSwapChainResources(uint32_t width, uint32_t height) {
    if (m_headless) {
        if (!CreateSharedOutputTarget(width, height)) {
            return false;
        }
    } else {
        CreateBackBufferRTVs();
    }
    if (!RecreateSceneTargets(width, height)) {
        return false;
    }
    if (!m_postProcess.Resize(width, height)) {
        SW_LOG_ERROR("DX12PostProcess::Resize(%ux%u) failed", width, height);
    }
    m_stats.width = width;
    m_stats.height = height;
    return true;
}

bool DX12Backend::ResizeHeadless(uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight) {
    if (!m_headless || width == 0 || height == 0) return false;

    m_queuedCmds.clear();
    m_rtBuildItems.clear();
    if (m_cmdListOpen && m_cmdList && m_cmdQueue) {
        m_cmdList->Close();
        m_cmdListOpen = false;
        ID3D12CommandList* lists[] = { m_cmdList.Get() };
        m_cmdQueue->ExecuteCommandLists(1, lists);
    }
    WaitForGpu();

    m_width = width;
    m_height = height;
    m_virtualWidth = virtualWidth > 0 ? virtualWidth : m_width;
    m_virtualHeight = virtualHeight > 0 ? virtualHeight : m_height;
    m_stats.virtualWidth = m_virtualWidth;
    m_stats.virtualHeight = m_virtualHeight;
    m_stats.borderless = true;

    m_sharedOutputTex.Reset();
    m_hdrMsaaTex.Reset();
    m_hdrTex.Reset();
    m_depthTex.Reset();

    const bool ok = CreateSwapChainResources(width, height);
    EnsureCommandListOpen();
    return ok;
}

bool DX12Backend::Resize(uint32_t width, uint32_t height, uint32_t virtualWidth, uint32_t virtualHeight, bool windowed) {
    if (!m_swapChain || width == 0 || height == 0) return false;

    m_queuedCmds.clear();
    m_rtBuildItems.clear();
    if (m_cmdListOpen && m_cmdList && m_cmdQueue) {
        m_cmdList->Close();
        m_cmdListOpen = false;
        ID3D12CommandList* lists[] = { m_cmdList.Get() };
        m_cmdQueue->ExecuteCommandLists(1, lists);
    }
    WaitForGpu();

    const bool wasWindowed = m_windowed;
    m_width = width;
    m_height = height;
    m_virtualWidth = virtualWidth > 0 ? virtualWidth : m_width;
    m_virtualHeight = virtualHeight > 0 ? virtualHeight : m_height;
    m_windowed = windowed;
    m_stats.virtualWidth = m_virtualWidth;
    m_stats.virtualHeight = m_virtualHeight;
    m_stats.borderless = !windowed;

    for (auto& bb : m_backBuffers) bb.Reset();
    m_hdrMsaaTex.Reset();
    m_hdrTex.Reset();
    m_depthTex.Reset();

    ApplyWindowMode(m_hwnd, width, height, windowed, wasWindowed && windowed);

    UINT flags = m_allowTearing ? DXGI_SWAP_CHAIN_FLAG_ALLOW_TEARING : 0;
    HRESULT hr = m_swapChain->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, flags);
    if (FAILED(hr)) {
        SW_LOG_ERROR("DX12Backend: ResizeBuffers failed (0x%08X)", hr);
        return false;
    }

    const bool ok = CreateSwapChainResources(width, height);
    EnsureCommandListOpen();
    return ok;
}

void DX12Backend::Shutdown() {
    m_queuedCmds.clear();
    m_rtBuildItems.clear();
    if (m_cmdListOpen && m_cmdList && m_cmdQueue) {
        m_cmdList->Close();
        m_cmdListOpen = false;
        ID3D12CommandList* lists[] = { m_cmdList.Get() };
        m_cmdQueue->ExecuteCommandLists(1, lists);
    }
    WaitForGpu();

    m_rt.Shutdown();
    m_deferredReleases.clear();
    m_buffers.clear();
    {
        std::lock_guard<std::mutex> lock(m_texMutex);
        m_textures.clear();
    }

    m_postProcess.Shutdown();
    m_pipeline.Shutdown();
    m_compiler.Shutdown();

    m_depthTex.Reset();
    m_hdrMsaaTex.Reset();
    m_hdrTex.Reset();
    m_sharedOutputTex.Reset();
    m_sharedFence.Reset();
    m_whiteTex.Reset();
    for (auto& bb : m_backBuffers) bb.Reset();
    for (auto& fc : m_frames) {
        if (fc.uploadRing && fc.uploadCpu) {
            fc.uploadRing->Unmap(0, nullptr);
            fc.uploadCpu = nullptr;
        }
        fc.uploadRing.Reset();
        fc.cmdAlloc.Reset();
    }

    if (m_fenceEvent) {
        CloseHandle(m_fenceEvent);
        m_fenceEvent = nullptr;
    }
    m_fence.Reset();
    m_cmdList.Reset();
    m_samplerHeap.Reset();
    m_srvHeap.Reset();
    m_dsvHeap.Reset();
    m_rtvHeap.Reset();
    m_swapChain.Reset();
    m_cmdQueue.Reset();
    m_device.Reset();
    m_factory.Reset();
}

BufferHandle DX12Backend::CreateBuffer(const BufferDesc& desc, const void* initialData) {
    return CreateBufferInternal(m_nextHandle++, desc, initialData);
}

void DX12Backend::CreateBufferWithHandle(BufferHandle handle, const BufferDesc& desc, const void* initialData) {
    if (handle >= m_nextHandle) m_nextHandle = handle + 1;
    CreateBufferInternal(handle, desc, initialData);
}

BufferHandle DX12Backend::CreateBufferInternal(BufferHandle handle, const BufferDesc& desc, const void* initialData) {
    if (!m_device || handle == 0 || desc.sizeBytes == 0) return 0;

    GPUBuffer gb{};
    gb.desc = desc;

    if (desc.isDynamic) {
        gb.cpuData.resize(desc.sizeBytes, 0);
        if (initialData) {
            std::memcpy(gb.cpuData.data(), initialData, desc.sizeBytes);
        }
        gb.dirty = true;
    } else {
        D3D12_HEAP_PROPERTIES hp{};
        hp.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC rd{};
        rd.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        rd.Width = desc.sizeBytes;
        rd.Height = 1;
        rd.DepthOrArraySize = 1;
        rd.MipLevels = 1;
        rd.SampleDesc.Count = 1;
        rd.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;

        gb.state = initialData ? D3D12_RESOURCE_STATE_COPY_DEST : D3D12_RESOURCE_STATE_GENERIC_READ;
        HRESULT hr = m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, gb.state, nullptr,
                                                       __uuidof(ID3D12Resource),
                                                       reinterpret_cast<void**>(gb.gpuRes.GetAddressOf()));
        if (FAILED(hr) || !gb.gpuRes) {
            SW_LOG_ERROR("DX12 CreateBuffer failed (size=%u hr=0x%08X)", desc.sizeBytes, hr);
            return 0;
        }

        if (desc.isIndex || desc.sizeBytes <= 8u * 1024u * 1024u) {
            gb.cpuData.resize(desc.sizeBytes, 0);
            if (initialData) {
                std::memcpy(gb.cpuData.data(), initialData, desc.sizeBytes);
            }
        }

        if (initialData) {
            if (EnsureUploadSpace(desc.sizeBytes + 64u)) {
                auto alloc = AllocateUpload(desc.sizeBytes, 16);
                if (alloc.cpu) {
                    std::memcpy(alloc.cpu, initialData, desc.sizeBytes);
                    m_cmdList->CopyBufferRegion(gb.gpuRes.Get(), 0, alloc.resource, alloc.offset, desc.sizeBytes);
                    TransitionResource(gb.gpuRes.Get(), gb.state, D3D12_RESOURCE_STATE_GENERIC_READ);
                }
            }
        }
    }

    m_buffers.emplace(handle, std::move(gb));
    return handle;
}

void DX12Backend::UpdateBuffer(BufferHandle handle, uint32_t offset, uint32_t size, const void* data) {
    if (!data || size == 0) return;
    auto it = m_buffers.find(handle);
    if (it == m_buffers.end()) return;
    auto& gb = it->second;
    if (offset + size > gb.desc.sizeBytes) return;

    if (gb.desc.isDynamic) {
        if (gb.cpuData.size() < gb.desc.sizeBytes) {
            gb.cpuData.resize(gb.desc.sizeBytes, 0);
        }
        std::memcpy(gb.cpuData.data() + offset, data, size);
        gb.dirty = true;
    } else if (gb.gpuRes) {
        if (!m_queuedCmds.empty() && gb.cpuData.size() == gb.desc.sizeBytes) {
            m_rt.OnBufferModifiedOrDestroyed(handle, m_fenceValue + 1);
            m_deferredReleases.push_back({m_fenceValue + 1, std::move(gb.gpuRes), -1});
            gb.desc.isDynamic = true;
            std::memcpy(gb.cpuData.data() + offset, data, size);
            gb.dirty = true;
            gb.uploadedEpoch = UINT64_MAX;
            Logger::LogOnce("DX12AutoPromoteDyn", LogLevel::Info,
                            "DX12Backend: auto-promoted mid-frame updated static buffer %u (%u bytes, isIndex=%d) to dynamic",
                            handle, gb.desc.sizeBytes, gb.desc.isIndex ? 1 : 0);
            return;
        }
        if (!m_queuedCmds.empty()) {
            FlushQueuedDraws(true);
        }
        if (gb.cpuData.size() == gb.desc.sizeBytes) {
            std::memcpy(gb.cpuData.data() + offset, data, size);
        }
        m_rt.OnBufferModifiedOrDestroyed(handle, m_fenceValue + 1);
        if (!EnsureUploadSpace(size + 64u)) return;
        TransitionResource(gb.gpuRes.Get(), gb.state, D3D12_RESOURCE_STATE_COPY_DEST);
        auto alloc = AllocateUpload(size, 16);
        if (alloc.cpu) {
            std::memcpy(alloc.cpu, data, size);
            m_cmdList->CopyBufferRegion(gb.gpuRes.Get(), offset, alloc.resource, alloc.offset, size);
        }
        TransitionResource(gb.gpuRes.Get(), gb.state, D3D12_RESOURCE_STATE_GENERIC_READ);
    }
}

void DX12Backend::DestroyBuffer(BufferHandle handle) {
    m_rt.OnBufferModifiedOrDestroyed(handle, m_fenceValue + 1);
    auto it = m_buffers.find(handle);
    if (it == m_buffers.end()) return;
    if (it->second.gpuRes) {
        m_deferredReleases.push_back({m_fenceValue + 1, std::move(it->second.gpuRes), -1});
    }
    m_buffers.erase(it);
}

TextureHandle DX12Backend::CreateTexture(const TextureDesc& desc) {
    return CreateTextureInternal(m_nextHandle++, desc);
}

void DX12Backend::CreateTextureWithHandle(TextureHandle handle, const TextureDesc& desc) {
    if (handle >= m_nextHandle) m_nextHandle = handle + 1;
    CreateTextureInternal(handle, desc);
}

TextureHandle DX12Backend::CreateTextureInternal(TextureHandle handle, const TextureDesc& desc) {
    if (!m_device || handle == 0 || desc.width == 0 || desc.height == 0) return 0;

    uint32_t srvSlot = 0;
    {
        std::lock_guard<std::mutex> lock(m_texMutex);
        if (m_freeSrvSlots.empty()) {
            SW_LOG_ERROR("DX12Backend: SRV descriptor pool exhausted (%u)", kMaxSrvSlots);
            return 0;
        }
        srvSlot = m_freeSrvSlots.back();
        m_freeSrvSlots.pop_back();
    }

    D3D12_HEAP_PROPERTIES hp{};
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;

    D3D12_RESOURCE_DESC rd{};
    rd.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    rd.Width = desc.width;
    rd.Height = desc.height;
    rd.DepthOrArraySize = 1;
    rd.MipLevels = static_cast<UINT16>(std::max(1u, desc.mipLevels));
    rd.Format = ToDXGIFormat(desc.format);
    rd.SampleDesc.Count = 1;
    rd.Flags = desc.isRenderTarget ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET : D3D12_RESOURCE_FLAG_NONE;

    D3D12_RESOURCE_STATES initState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    Microsoft::WRL::ComPtr<ID3D12Resource> tex;
    HRESULT hr = m_device->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &rd, initState, nullptr,
                                                   __uuidof(ID3D12Resource),
                                                   reinterpret_cast<void**>(tex.GetAddressOf()));
    if (FAILED(hr) || !tex) {
        SW_LOG_ERROR("DX12 CreateCommittedResource texture failed (%ux%u mips=%u fmt=%u hr=0x%08X)",
                     desc.width, desc.height, rd.MipLevels, static_cast<uint32_t>(desc.format), hr);
        std::lock_guard<std::mutex> lock(m_texMutex);
        m_freeSrvSlots.push_back(srvSlot);
        return 0;
    }

    D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = rd.Format;
    srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    srvDesc.Texture2D.MipLevels = rd.MipLevels;
    m_device->CreateShaderResourceView(tex.Get(), &srvDesc, GetSrvCpu(srvSlot));

    bool isTacUI = false;
    bool isLightEmit = false;
    ClassifyTextureName(desc.debugName, isTacUI, isLightEmit);

    GPUTexture gt{};
    gt.desc           = desc;
    gt.dxgiFormat     = rd.Format;
    gt.texture        = std::move(tex);
    gt.state          = initState;
    gt.srvSlot        = srvSlot;
    gt.isTacticalUI   = isTacUI;
    gt.isLightEmitter = isLightEmit;

    std::lock_guard<std::mutex> lock(m_texMutex);
    m_textures.emplace(handle, std::move(gt));
    return handle;
}

void DX12Backend::UpdateTextureMip(TextureHandle handle, uint32_t mip, const void* data, uint32_t rowPitch) {
    if (!data) return;

    ID3D12Resource* tex = nullptr;
    RHIFormat fmt = RHIFormat::B8G8R8A8_UNorm;
    uint32_t baseW = 1, baseH = 1;
    D3D12_RESOURCE_STATES curState = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    {
        std::lock_guard<std::mutex> lock(m_texMutex);
        auto it = m_textures.find(handle);
        if (it == m_textures.end()) return;
        tex = it->second.texture.Get();
        fmt = it->second.desc.format;
        baseW = it->second.desc.width;
        baseH = it->second.desc.height;
        curState = it->second.state;
        it->second.state = D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE;
    }
    if (!tex) return;

    const uint32_t mipW = std::max(1u, baseW >> mip);
    const uint32_t mipH = std::max(1u, baseH >> mip);

    std::vector<uint8_t> expanded;
    const uint8_t* srcPtr = static_cast<const uint8_t*>(data);
    uint32_t srcPitch = rowPitch;
    if (!IsCompressedFormat(fmt) && fmt != RHIFormat::B8G8R8A8_UNorm) {
        ConvertMipToBGRA8(fmt, mipW, mipH, srcPtr, rowPitch, expanded);
        srcPtr = expanded.data();
        srcPitch = mipW * 4;
    }

    if (mip == 0) {
        const Float4 avg = ComputeAverageTextureColor(fmt, mipW, mipH, srcPtr, srcPitch);
        std::lock_guard<std::mutex> lock(m_texMutex);
        auto it = m_textures.find(handle);
        if (it != m_textures.end()) {
            it->second.avgColor = avg;
        }
    }

    D3D12_RESOURCE_DESC rd = tex->GetDesc();
    if (mip >= rd.MipLevels) return;

    D3D12_PLACED_SUBRESOURCE_FOOTPRINT fp{};
    UINT numRows = 0;
    UINT64 rowSizeInBytes = 0, totalBytes = 0;
    m_device->GetCopyableFootprints(&rd, mip, 1, 0, &fp, &numRows, &rowSizeInBytes, &totalBytes);
    if (totalBytes == 0 || totalBytes > kUploadRingSize) return;

    if (!EnsureUploadSpace(static_cast<uint32_t>(totalBytes) + 512u)) return;
    TransitionResource(tex, curState, D3D12_RESOURCE_STATE_COPY_DEST);

    auto alloc = AllocateUpload(static_cast<uint32_t>(totalBytes), D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT);
    if (alloc.cpu) {
        const size_t copyBytes = static_cast<size_t>(std::min<UINT64>(rowSizeInBytes, srcPitch));
        for (UINT r = 0; r < numRows; ++r) {
            std::memcpy(alloc.cpu + static_cast<size_t>(r) * fp.Footprint.RowPitch,
                        srcPtr + static_cast<size_t>(r) * srcPitch,
                        copyBytes);
        }

        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = tex;
        dst.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        dst.SubresourceIndex = mip;

        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = alloc.resource;
        src.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        src.PlacedFootprint = fp;
        src.PlacedFootprint.Offset += alloc.offset;

        m_cmdList->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
    }

    TransitionResource(tex, curState, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
}

void DX12Backend::SetTextureDebugName(TextureHandle handle, const char* name) {
    bool isTacUI = false;
    bool isLightEmit = false;
    if (name) {
        ClassifyTextureName(name, isTacUI, isLightEmit);
    }
    std::lock_guard<std::mutex> lock(m_texMutex);
    auto it = m_textures.find(handle);
    if (it != m_textures.end() && name) {
        it->second.desc.debugName = name;
        it->second.isTacticalUI   = isTacUI;
        it->second.isLightEmitter = isLightEmit;
    }
}

void DX12Backend::DestroyTexture(TextureHandle handle) {
    std::lock_guard<std::mutex> lock(m_texMutex);
    auto it = m_textures.find(handle);
    if (it == m_textures.end()) return;
    if (it->second.texture) {
        m_deferredReleases.push_back({
            m_fenceValue + 1,
            std::move(it->second.texture),
            static_cast<int32_t>(it->second.srvSlot)
        });
    } else if (it->second.srvSlot >= kFirstTexSrvSlot) {
        m_freeSrvSlots.push_back(it->second.srvSlot);
    }
    m_textures.erase(it);
}

DXGI_FORMAT DX12Backend::GetSceneRTVFormat() const {
    return (m_postProcess.IsReady() && m_hdrTex) ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM;
}

uint32_t DX12Backend::GetSceneSampleCount() const {
    return (m_postProcess.IsReady() && m_hdrTex) ? m_msaaSamples : 1u;
}

D3D12_CPU_DESCRIPTOR_HANDLE DX12Backend::GetSceneRTV() const {
    if (m_postProcess.IsReady() && m_hdrTex) {
        if (m_msaaSamples > 1 && m_hdrMsaaTex) {
            return GetRtvCpu(3);
        }
        return GetRtvCpu(2);
    }
    if (m_headless) {
        return GetRtvCpu(0);
    }
    const uint32_t bbIdx = m_swapChain ? m_swapChain->GetCurrentBackBufferIndex() : 0u;
    return GetRtvCpu(bbIdx);
}

void DX12Backend::EnsureSceneTargetRenderable() {
    EnsureCommandListOpen();
    if (m_postProcess.IsReady() && m_hdrTex) {
        if (m_msaaSamples > 1 && m_hdrMsaaTex) {
            TransitionResource(m_hdrMsaaTex.Get(), m_hdrMsaaState, D3D12_RESOURCE_STATE_RENDER_TARGET);
        } else {
            TransitionResource(m_hdrTex.Get(), m_hdrState, D3D12_RESOURCE_STATE_RENDER_TARGET);
        }
    } else if (m_headless && m_sharedOutputTex) {
        TransitionResource(m_sharedOutputTex.Get(), m_sharedOutputState, D3D12_RESOURCE_STATE_RENDER_TARGET);
    } else if (m_swapChain) {
        const uint32_t bbIdx = m_swapChain->GetCurrentBackBufferIndex();
        TransitionResource(m_backBuffers[bbIdx].Get(), m_backBufferStates[bbIdx], D3D12_RESOURCE_STATE_RENDER_TARGET);
    }
}

void DX12Backend::ExecuteClearImmediate(bool color, bool depth, bool stencil, uint32_t argb, float z, uint32_t s) {
    EnsureSceneTargetRenderable();
    if (color) {
        const float rgba[4] = {
            ((argb >> 16) & 0xFF) / 255.0f,
            ((argb >> 8)  & 0xFF) / 255.0f,
            ((argb)       & 0xFF) / 255.0f,
            ((argb >> 24) & 0xFF) / 255.0f
        };
        m_cmdList->ClearRenderTargetView(GetSceneRTV(), rgba, 0, nullptr);
    }
    if ((depth || stencil) && m_depthTex) {
        D3D12_CLEAR_FLAGS flags = static_cast<D3D12_CLEAR_FLAGS>(
            (depth ? D3D12_CLEAR_FLAG_DEPTH : 0) | (stencil ? D3D12_CLEAR_FLAG_STENCIL : 0));
        m_cmdList->ClearDepthStencilView(GetDsvCpu(0), flags, z, static_cast<UINT8>(s & 0xFFu), 0, nullptr);
    }
}

void DX12Backend::Clear(bool color, bool depth, bool stencil, uint32_t argb, float z, uint32_t s) {
    if (m_rt.IsReady()) {
        QueuedCmd cmd{};
        cmd.type         = QueuedCmd::Type::Clear;
        cmd.clearColor   = color;
        cmd.clearDepth   = depth;
        cmd.clearStencil = stencil;
        cmd.clearArgb    = argb;
        cmd.clearZ       = z;
        cmd.clearS       = s;
        m_queuedCmds.push_back(cmd);
        return;
    }
    ExecuteClearImmediate(color, depth, stencil, argb, z, s);
}

void DX12Backend::BeginFrame() {
    m_stats.drawCalls3D = 0;
    m_stats.drawCallsUI = 0;
    m_stats.triangles3D = 0;
    m_stats.trianglesUI = 0;
    m_frameTlasInstances = 0;
    m_frameDynLights     = 0;
    m_hasSample3DState   = false;
    if (m_rt.IsReady()) {
        // Note: Do NOT clear m_queuedCmds/m_rtBuildItems here!
        // The game calls IDirect3DDevice9::Clear BEFORE BeginScene(),
        // so m_queuedCmds already holds the frame's Clear command.
        return;
    }
    EnsureSceneTargetRenderable();
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = GetSceneRTV();
    D3D12_CPU_DESCRIPTOR_HANDLE dsv = GetDsvCpu(0);
    m_cmdList->OMSetRenderTargets(1, &rtv, FALSE, m_depthTex ? &dsv : nullptr);
}

bool DX12Backend::IsRTCasterDraw(const FFPState& state, PrimitiveType prim) {
    if (!m_rt.IsReady()) return false;
    const uint32_t posMask = state.fvf & D3DFVF_POSITION_MASK;
    const bool isAdditive = state.alphaBlendEnable && (state.destBlend == D3DBLEND_ONE);
    const bool isFullVp = (state.viewport.width  >= static_cast<float>(m_virtualWidth)  * 0.65f) &&
                          (state.viewport.height >= static_cast<float>(m_virtualHeight) * 0.65f);
    const bool caster = state.renderPass == RenderPass::Scene3D &&
                        posMask != D3DFVF_XYZRHW && posMask != 0 &&
                        state.zEnable && state.zWriteEnable &&
                        !isAdditive &&
                        state.lightingEnable &&
                        (state.fvf & D3DFVF_NORMAL) != 0 &&
                        (prim == PrimitiveType::TriangleList || prim == PrimitiveType::TriangleStrip) &&
                        isFullVp;
    if (!caster && !m_hasSample3DState && state.renderPass == RenderPass::Scene3D && posMask != D3DFVF_XYZRHW) {
        m_hasSample3DState = true;
        m_sample3DState = state;
        m_sample3DPrim = prim;
    }
    return caster;
}

Float4 DX12Backend::GetTextureAvgColor(TextureHandle handle) const {
    if (handle == 0) {
        return {1.0f, 1.0f, 1.0f, 1.0f};
    }
    std::lock_guard<std::mutex> lock(m_texMutex);
    auto it = m_textures.find(handle);
    if (it != m_textures.end()) {
        return it->second.avgColor;
    }
    return {0.65f, 0.65f, 0.70f, 1.0f};
}

void DX12Backend::GetTextureFlags(TextureHandle handle, bool& outIsTacticalUI, bool& outIsLightEmitter) const {
    outIsTacticalUI = false;
    outIsLightEmitter = false;
    if (handle == 0) return;
    std::lock_guard<std::mutex> lock(m_texMutex);
    auto it = m_textures.find(handle);
    if (it != m_textures.end()) {
        outIsTacticalUI   = it->second.isTacticalUI;
        outIsLightEmitter = it->second.isLightEmitter;
    }
}

void DX12Backend::TryRecordRTLightCandidate(PrimitiveType prim,
                                             const FFPState& state,
                                             const void* cpuVerts,
                                             uint32_t vcount,
                                             uint32_t stride,
                                             uint32_t startVert) {
    if (!m_rt.IsReady()) return;
    const uint32_t posMask = state.fvf & D3DFVF_POSITION_MASK;
    const bool isTriPrim = (prim == PrimitiveType::TriangleList ||
                            prim == PrimitiveType::TriangleStrip ||
                            prim == PrimitiveType::TriangleFan);
    const bool isFullVp = (state.viewport.width  >= static_cast<float>(m_virtualWidth)  * 0.65f) &&
                          (state.viewport.height >= static_cast<float>(m_virtualHeight) * 0.65f);
    if (!isTriPrim || !state.zEnable || state.boundTextures[0] == 0 ||
        state.renderPass != RenderPass::Scene3D || posMask == D3DFVF_XYZRHW || posMask == 0 ||
        !state.alphaBlendEnable || state.destBlend != D3DBLEND_ONE || !isFullVp) {
        return;
    }

    bool isTacticalUI = false;
    bool isLightEmitter = false;
    GetTextureFlags(state.boundTextures[0], isTacticalUI, isLightEmitter);
    if (isTacticalUI || !isLightEmitter) {
        return;
    }

    Float4 worldCenter{};
    float approxRadius = 26.0f;
    Float4 vtxColor{1.0f, 1.0f, 1.0f, 1.0f};

    if (cpuVerts && stride >= 12 && vcount > startVert) {
        const uint32_t avail = vcount - startVert;
        const uint32_t step = std::max(1u, avail / 16u);
        const int32_t diffOff = GetDiffuseOffsetForFVF(state.fvf);

        double sx = 0.0, sy = 0.0, sz = 0.0;
        double sr = 0.0, sg = 0.0, sb = 0.0;
        uint32_t cnt = 0;

        float minX = 1e9f, minY = 1e9f, minZ = 1e9f;
        float maxX = -1e9f, maxY = -1e9f, maxZ = -1e9f;

        const auto* base = static_cast<const uint8_t*>(cpuVerts);
        for (uint32_t i = 0; i < avail && cnt < 16u; i += step) {
            const uint8_t* vptr = base + static_cast<size_t>(startVert + i) * stride;
            float p[3] = {};
            std::memcpy(p, vptr, sizeof(p));
            const Float4 wp = MulPointWorld(p[0], p[1], p[2], state.world);
            sx += wp.x; sy += wp.y; sz += wp.z;
            minX = std::min(minX, wp.x); maxX = std::max(maxX, wp.x);
            minY = std::min(minY, wp.y); maxY = std::max(maxY, wp.y);
            minZ = std::min(minZ, wp.z); maxZ = std::max(maxZ, wp.z);

            if (diffOff >= 0 && static_cast<uint32_t>(diffOff) + 4u <= stride) {
                uint32_t argb = 0;
                std::memcpy(&argb, vptr + diffOff, 4);
                sr += ((argb >> 16) & 0xFF) / 255.0;
                sg += ((argb >> 8)  & 0xFF) / 255.0;
                sb += ((argb)       & 0xFF) / 255.0;
            }
            ++cnt;
        }
        if (cnt > 0) {
            worldCenter = {
                static_cast<float>(sx / cnt),
                static_cast<float>(sy / cnt),
                static_cast<float>(sz / cnt),
                1.0f
            };
            const float ex = maxX - minX;
            const float ey = maxY - minY;
            const float ez = maxZ - minZ;
            const float diag = std::sqrt(ex * ex + ey * ey + ez * ez);
            approxRadius = std::clamp(diag * 0.85f + 12.0f, 15.0f, 220.0f);
            if (diffOff >= 0) {
                vtxColor = {
                    static_cast<float>(sr / cnt),
                    static_cast<float>(sg / cnt),
                    static_cast<float>(sb / cnt),
                    1.0f
                };
            }
        }
    } else {
        worldCenter = {state.world.m[3][0], state.world.m[3][1], state.world.m[3][2], 1.0f};
    }

    const float dx = worldCenter.x - m_frameCameraPosWorld.x;
    const float dy = worldCenter.y - m_frameCameraPosWorld.y;
    const float dz = worldCenter.z - m_frameCameraPosWorld.z;
    if (dx * dx + dy * dy + dz * dz > 2500.0f * 2500.0f) {
        return;
    }

    Float4 baseCol = vtxColor;
    if ((state.fvf & D3DFVF_DIFFUSE) == 0 || !cpuVerts) {
        if (state.tss[0].colorArg1 == D3DTA_TFACTOR || state.tss[0].colorArg2 == D3DTA_TFACTOR) {
            const uint32_t tf = state.textureFactor;
            baseCol = {
                ((tf >> 16) & 0xFF) / 255.0f,
                ((tf >> 8)  & 0xFF) / 255.0f,
                ((tf)       & 0xFF) / 255.0f,
                1.0f
            };
        } else {
            baseCol = state.material.diffuse;
        }
    }
    const Float4 texCol = GetTextureAvgColor(state.boundTextures[0]);
    const Float4 finalCol = {
        baseCol.x * texCol.x,
        baseCol.y * texCol.y,
        baseCol.z * texCol.z,
        1.0f
    };
    m_rt.AddDynamicLightCandidate(worldCenter, finalCol, approxRadius);
}

bool DX12Backend::PrepareDrawState(const FFPState& state, PrimitiveType prim, QueuedCmd& outCmd) {
    const DXGI_FORMAT rtvFmt = GetSceneRTVFormat();
    const DXGI_FORMAT dsvFmt = m_depthTex ? DXGI_FORMAT_D24_UNORM_S8_UINT : DXGI_FORMAT_UNKNOWN;
    const uint32_t samples = GetSceneSampleCount();

    ID3D12PipelineState* pso = m_pipeline.GetOrCreatePSO(state, m_overrides, prim, rtvFmt, dsvFmt, samples);
    if (!pso) return false;

    const float scaleX = static_cast<float>(m_width)  / static_cast<float>(std::max(1u, m_virtualWidth));
    const float scaleY = static_cast<float>(m_height) / static_cast<float>(std::max(1u, m_virtualHeight));
    const float virtW = state.viewport.width  > 0.f ? state.viewport.width  : 1.f;
    const float virtH = state.viewport.height > 0.f ? state.viewport.height : 1.f;
    const bool isFullVp = (virtW >= static_cast<float>(m_virtualWidth)  * 0.65f) &&
                          (virtH >= static_cast<float>(m_virtualHeight) * 0.65f);

    if (state.renderPass == RenderPass::Scene3D &&
        (state.fvf & D3DFVF_POSITION_MASK) != D3DFVF_XYZRHW &&
        isFullVp) {
        m_frameCameraPosWorld = ExtractCameraWorldPos(state.view);
    }

    D3D12_VIEWPORT physVp{};
    physVp.TopLeftX = std::max(0.0f, state.viewport.x * scaleX);
    physVp.TopLeftY = std::max(0.0f, state.viewport.y * scaleY);
    physVp.Width    = std::max(1.0f, virtW * scaleX);
    physVp.Height   = std::max(1.0f, virtH * scaleY);
    physVp.MinDepth = state.viewport.minZ;
    physVp.MaxDepth = state.viewport.maxZ;

    D3D12_RECT rc{};
    if (state.scissorEnable) {
        rc.left   = static_cast<LONG>(std::lround(state.scissorRect.left   * scaleX));
        rc.top    = static_cast<LONG>(std::lround(state.scissorRect.top    * scaleY));
        rc.right  = static_cast<LONG>(std::lround(state.scissorRect.right  * scaleX));
        rc.bottom = static_cast<LONG>(std::lround(state.scissorRect.bottom * scaleY));
    } else {
        rc.left   = static_cast<LONG>(physVp.TopLeftX);
        rc.top    = static_cast<LONG>(physVp.TopLeftY);
        rc.right  = static_cast<LONG>(physVp.TopLeftX + physVp.Width);
        rc.bottom = static_cast<LONG>(physVp.TopLeftY + physVp.Height);
    }
    const LONG maxW = static_cast<LONG>(m_width);
    const LONG maxH = static_cast<LONG>(m_height);
    rc.left   = std::clamp(rc.left,   0L, maxW);
    rc.top    = std::clamp(rc.top,    0L, maxH);
    rc.right  = std::clamp(rc.right,  rc.left, maxW);
    rc.bottom = std::clamp(rc.bottom, rc.top,  maxH);

    const uint32_t tSize = DX12Pipeline::GetTransformCBSize();
    const uint32_t lSize = DX12Pipeline::GetLightingCBSize();
    const uint32_t pSize = DX12Pipeline::GetPixelCBSize();
    auto cbAlloc = AllocateUpload(tSize + lSize + pSize, D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
    if (!cbAlloc.cpu) return false;

    uint32_t srvSlots[2] = { kSlotWhiteTex, kSlotWhiteTex };
    bool tex0IsTacticalUI = false;
    {
        std::lock_guard<std::mutex> lock(m_texMutex);
        for (int i = 0; i < 2; ++i) {
            if (state.boundTextures[i] != 0) {
                auto it = m_textures.find(state.boundTextures[i]);
                if (it != m_textures.end()) {
                    srvSlots[i] = it->second.srvSlot;
                    if (i == 0) {
                        tex0IsTacticalUI = it->second.isTacticalUI;
                    }
                }
            }
        }
    }

    const bool isTriPrim = (prim == PrimitiveType::TriangleList ||
                            prim == PrimitiveType::TriangleStrip ||
                            prim == PrimitiveType::TriangleFan);
    const bool allowHdrBoost = isTriPrim && state.zEnable && (state.boundTextures[0] != 0) && !tex0IsTacticalUI;

    DX12Pipeline::FillConstantBuffers(
        state, m_overrides, virtW, virtH, physVp.MinDepth, physVp.MaxDepth,
        cbAlloc.cpu, cbAlloc.cpu + tSize, cbAlloc.cpu + tSize + lSize, isFullVp, allowHdrBoost);

    outCmd.type          = QueuedCmd::Type::Draw;
    outCmd.pso           = pso;
    outCmd.viewport      = physVp;
    outCmd.scissorRect   = rc;
    outCmd.cbTransformVA = cbAlloc.gpuVA;
    outCmd.cbLightingVA  = cbAlloc.gpuVA + tSize;
    outCmd.cbPixelVA     = cbAlloc.gpuVA + tSize + lSize;
    outCmd.srv0          = GetSrvGpu(srvSlots[0]);
    outCmd.srv1          = GetSrvGpu(srvSlots[1]);
    outCmd.samp0         = m_pipeline.GetOrCreateSampler(state.samplers[0], m_overrides.forceAnisotropy);
    outCmd.samp1         = m_pipeline.GetOrCreateSampler(state.samplers[1], m_overrides.forceAnisotropy);
    return true;
}

void DX12Backend::FlushQueuedDraws(bool buildRT) {
    if (!m_rt.IsReady() || m_queuedCmds.empty()) {
        m_queuedCmds.clear();
        m_rtBuildItems.clear();
        return;
    }

    EnsureCommandListOpen();

    if (buildRT) {
        if (m_rtBuildItems.empty() && m_stats.drawCalls3D > 0) {
            if (m_hasSample3DState) {
                Logger::LogOnce("DXRNoCasters3D", LogLevel::Info,
                                "DXR: %u Scene3D draws produced 0 casters! Sample: fvf=0x%08X prim=%u zEn=%d zWr=%d alphaB=%d srcB=%u dstB=%u lit=%d vp=%.0fx%.0f virt=%ux%u",
                                m_stats.drawCalls3D, m_sample3DState.fvf, static_cast<uint32_t>(m_sample3DPrim),
                                m_sample3DState.zEnable ? 1 : 0, m_sample3DState.zWriteEnable ? 1 : 0,
                                m_sample3DState.alphaBlendEnable ? 1 : 0, m_sample3DState.srcBlend, m_sample3DState.destBlend,
                                m_sample3DState.lightingEnable ? 1 : 0,
                                m_sample3DState.viewport.width, m_sample3DState.viewport.height,
                                m_virtualWidth, m_virtualHeight);
            } else {
                Logger::LogOnce("DXRNoCasters3DNoSample", LogLevel::Info,
                                "DXR: %u Scene3D draws produced 0 casters (no non-XYZRHW sample)",
                                m_stats.drawCalls3D);
            }
        }
        m_rt.BuildScene(m_cmdList.Get(), m_frameIdx, m_totalFrames,
                        m_rtBuildItems, m_frameCameraPosWorld, m_overrides, m_fenceValue + 1);
        m_frameTlasInstances = std::max(m_frameTlasInstances, m_rt.GetLastTlasInstances());
        m_frameDynLights     = std::max(m_frameDynLights, m_rt.GetLastDynLightCount());
        if (!m_rtBuildItems.empty()) {
            Logger::LogOnce("DXRFirstTLASBuild", LogLevel::Info,
                            "DXR first active TLAS: items=%zu cachedBLAS=%u tlasInstances=%u dynLights=%u",
                            m_rtBuildItems.size(), m_rt.GetCachedBlasCount(),
                            m_rt.GetLastTlasInstances(), m_rt.GetLastDynLightCount());
        }
    } else {
        DebugOverrides disabledOv = m_overrides;
        disabledOv.rtEnabled = false;
        std::vector<RTBuildItem> emptyItems;
        m_rt.BuildScene(m_cmdList.Get(), m_frameIdx, m_totalFrames,
                        emptyItems, m_frameCameraPosWorld, disabledOv, m_fenceValue + 1);
    }

    if (!m_queuedCmds.empty()) {
        EnsureSceneTargetRenderable();
        const D3D12_CPU_DESCRIPTOR_HANDLE rtv = GetSceneRTV();
        const D3D12_CPU_DESCRIPTOR_HANDLE dsv = GetDsvCpu(0);
        const D3D12_VERTEX_BUFFER_VIEW defVbv = m_pipeline.GetDefaultAttrVBV();

        bool rootBound = false;
        ID3D12PipelineState* lastPso = nullptr;

        for (const auto& q : m_queuedCmds) {
            if (q.type == QueuedCmd::Type::Clear) {
                ExecuteClearImmediate(q.clearColor, q.clearDepth, q.clearStencil, q.clearArgb, q.clearZ, q.clearS);
                continue;
            }

            if (!rootBound) {
                ID3D12DescriptorHeap* heaps[2] = { m_srvHeap.Get(), m_samplerHeap.Get() };
                m_cmdList->SetDescriptorHeaps(2, heaps);
                m_cmdList->SetGraphicsRootSignature(m_pipeline.GetRootSignature());
                m_cmdList->SetGraphicsRootShaderResourceView(7, m_rt.GetActiveTlasVA());
                m_cmdList->SetGraphicsRootShaderResourceView(8, m_rt.GetActiveMetaVA());
                m_cmdList->SetGraphicsRootConstantBufferView(9, m_rt.GetActiveCbVA());
                m_cmdList->OMSetRenderTargets(1, &rtv, FALSE, m_depthTex ? &dsv : nullptr);
                m_cmdList->IASetVertexBuffers(1, 1, &defVbv);
                rootBound = true;
            }

            if (q.pso != lastPso) {
                m_cmdList->SetPipelineState(q.pso);
                lastPso = q.pso;
            }

            m_cmdList->RSSetViewports(1, &q.viewport);
            m_cmdList->RSSetScissorRects(1, &q.scissorRect);
            m_cmdList->SetGraphicsRootConstantBufferView(0, q.cbTransformVA);
            m_cmdList->SetGraphicsRootConstantBufferView(1, q.cbLightingVA);
            m_cmdList->SetGraphicsRootConstantBufferView(2, q.cbPixelVA);
            m_cmdList->SetGraphicsRootDescriptorTable(3, q.srv0);
            m_cmdList->SetGraphicsRootDescriptorTable(4, q.srv1);
            m_cmdList->SetGraphicsRootDescriptorTable(5, q.samp0);
            m_cmdList->SetGraphicsRootDescriptorTable(6, q.samp1);
            m_cmdList->IASetVertexBuffers(0, 1, &q.vbv);
            m_cmdList->IASetPrimitiveTopology(q.topology);

            if (q.hasIB) {
                m_cmdList->IASetIndexBuffer(&q.ibv);
                m_cmdList->DrawIndexedInstanced(q.vertexOrIndexCount, 1, q.startVertexOrIndex, q.baseVertex, 0);
            } else {
                m_cmdList->DrawInstanced(q.vertexOrIndexCount, 1, q.startVertexOrIndex, 0);
            }
        }
    }

    m_queuedCmds.clear();
    m_rtBuildItems.clear();
}

bool DX12Backend::BindDrawState(const FFPState& state, PrimitiveType prim) {
    EnsureSceneTargetRenderable();

    const DXGI_FORMAT rtvFmt = GetSceneRTVFormat();
    const DXGI_FORMAT dsvFmt = m_depthTex ? DXGI_FORMAT_D24_UNORM_S8_UINT : DXGI_FORMAT_UNKNOWN;
    const uint32_t samples = GetSceneSampleCount();

    ID3D12PipelineState* pso = m_pipeline.GetOrCreatePSO(state, m_overrides, prim, rtvFmt, dsvFmt, samples);
    if (!pso) return false;

    ID3D12DescriptorHeap* heaps[2] = { m_srvHeap.Get(), m_samplerHeap.Get() };
    m_cmdList->SetDescriptorHeaps(2, heaps);
    m_cmdList->SetGraphicsRootSignature(m_pipeline.GetRootSignature());
    m_cmdList->SetPipelineState(pso);

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = GetSceneRTV();
    D3D12_CPU_DESCRIPTOR_HANDLE dsv = GetDsvCpu(0);
    m_cmdList->OMSetRenderTargets(1, &rtv, FALSE, m_depthTex ? &dsv : nullptr);

    const float scaleX = static_cast<float>(m_width)  / static_cast<float>(std::max(1u, m_virtualWidth));
    const float scaleY = static_cast<float>(m_height) / static_cast<float>(std::max(1u, m_virtualHeight));
    const float virtW = state.viewport.width  > 0.f ? state.viewport.width  : 1.f;
    const float virtH = state.viewport.height > 0.f ? state.viewport.height : 1.f;

    D3D12_VIEWPORT physVp{};
    physVp.TopLeftX = std::max(0.0f, state.viewport.x * scaleX);
    physVp.TopLeftY = std::max(0.0f, state.viewport.y * scaleY);
    physVp.Width    = std::max(1.0f, virtW * scaleX);
    physVp.Height   = std::max(1.0f, virtH * scaleY);
    physVp.MinDepth = state.viewport.minZ;
    physVp.MaxDepth = state.viewport.maxZ;
    m_cmdList->RSSetViewports(1, &physVp);

    D3D12_RECT rc{};
    if (state.scissorEnable) {
        rc.left   = static_cast<LONG>(std::lround(state.scissorRect.left   * scaleX));
        rc.top    = static_cast<LONG>(std::lround(state.scissorRect.top    * scaleY));
        rc.right  = static_cast<LONG>(std::lround(state.scissorRect.right  * scaleX));
        rc.bottom = static_cast<LONG>(std::lround(state.scissorRect.bottom * scaleY));
    } else {
        rc.left   = static_cast<LONG>(physVp.TopLeftX);
        rc.top    = static_cast<LONG>(physVp.TopLeftY);
        rc.right  = static_cast<LONG>(physVp.TopLeftX + physVp.Width);
        rc.bottom = static_cast<LONG>(physVp.TopLeftY + physVp.Height);
    }
    const LONG maxW = static_cast<LONG>(m_width);
    const LONG maxH = static_cast<LONG>(m_height);
    rc.left   = std::clamp(rc.left,   0L, maxW);
    rc.top    = std::clamp(rc.top,    0L, maxH);
    rc.right  = std::clamp(rc.right,  rc.left, maxW);
    rc.bottom = std::clamp(rc.bottom, rc.top,  maxH);
    m_cmdList->RSSetScissorRects(1, &rc);

    const uint32_t tSize = DX12Pipeline::GetTransformCBSize();
    const uint32_t lSize = DX12Pipeline::GetLightingCBSize();
    const uint32_t pSize = DX12Pipeline::GetPixelCBSize();
    auto cbAlloc = AllocateUpload(tSize + lSize + pSize, D3D12_CONSTANT_BUFFER_DATA_PLACEMENT_ALIGNMENT);
    if (!cbAlloc.cpu) return false;

    uint32_t srvSlots[2] = { kSlotWhiteTex, kSlotWhiteTex };
    bool tex0IsTacticalUI = false;
    {
        std::lock_guard<std::mutex> lock(m_texMutex);
        for (int i = 0; i < 2; ++i) {
            if (state.boundTextures[i] != 0) {
                auto it = m_textures.find(state.boundTextures[i]);
                if (it != m_textures.end()) {
                    srvSlots[i] = it->second.srvSlot;
                    if (i == 0) {
                        tex0IsTacticalUI = it->second.isTacticalUI;
                    }
                }
            }
        }
    }

    const bool isTriPrim = (prim == PrimitiveType::TriangleList ||
                            prim == PrimitiveType::TriangleStrip ||
                            prim == PrimitiveType::TriangleFan);
    const bool allowHdrBoost = isTriPrim && state.zEnable && (state.boundTextures[0] != 0) && !tex0IsTacticalUI;

    DX12Pipeline::FillConstantBuffers(
        state, m_overrides, virtW, virtH, physVp.MinDepth, physVp.MaxDepth,
        cbAlloc.cpu, cbAlloc.cpu + tSize, cbAlloc.cpu + tSize + lSize, false, allowHdrBoost);

    m_cmdList->SetGraphicsRootConstantBufferView(0, cbAlloc.gpuVA);
    m_cmdList->SetGraphicsRootConstantBufferView(1, cbAlloc.gpuVA + tSize);
    m_cmdList->SetGraphicsRootConstantBufferView(2, cbAlloc.gpuVA + tSize + lSize);

    m_cmdList->SetGraphicsRootDescriptorTable(3, GetSrvGpu(srvSlots[0]));
    m_cmdList->SetGraphicsRootDescriptorTable(4, GetSrvGpu(srvSlots[1]));
    m_cmdList->SetGraphicsRootDescriptorTable(5, m_pipeline.GetOrCreateSampler(state.samplers[0], m_overrides.forceAnisotropy));
    m_cmdList->SetGraphicsRootDescriptorTable(6, m_pipeline.GetOrCreateSampler(state.samplers[1], m_overrides.forceAnisotropy));

    D3D12_VERTEX_BUFFER_VIEW defVbv = m_pipeline.GetDefaultAttrVBV();
    m_cmdList->IASetVertexBuffers(1, 1, &defVbv);
    return true;
}

void DX12Backend::RecordDrawStats(PrimitiveType prim, uint32_t primCount, RenderPass pass) {
    uint32_t tris = 0;
    if (prim == PrimitiveType::TriangleList || prim == PrimitiveType::TriangleStrip || prim == PrimitiveType::TriangleFan) {
        tris = primCount;
    }
    if (pass == RenderPass::UI) {
        m_stats.drawCallsUI++;
        m_stats.trianglesUI += tris;
    } else {
        m_stats.drawCalls3D++;
        m_stats.triangles3D += tris;
    }
}

void DX12Backend::Draw(PrimitiveType prim, BufferHandle vb, uint32_t startVertex, uint32_t primCount, const FFPState& state) {
    if (primCount == 0) return;
    if (state.renderPass == RenderPass::Scene3D && !m_overrides.show3D) return;
    if (state.renderPass == RenderPass::UI      && !m_overrides.showUI) return;

    auto vbIt = m_buffers.find(vb);
    if (vbIt == m_buffers.end()) return;
    auto& gvb = vbIt->second;

    const bool deferred = m_rt.IsReady();
    const bool isCaster = IsRTCasterDraw(state, prim);

    const uint32_t vertCount = PrimCountToVertexCount(prim, primCount);
    const uint32_t startByte = startVertex * state.vertexStride;
    const uint32_t sliceBytes = vertCount * state.vertexStride;
    const bool canSliceDyn = gvb.desc.isDynamic && (state.vertexStride > 0) && (sliceBytes > 0) &&
                             (startByte + sliceBytes <= gvb.desc.sizeBytes) &&
                             (startByte + sliceBytes <= gvb.cpuData.size());
    const uint32_t dynVbUploadBytes = gvb.desc.isDynamic ? (canSliceDyn ? sliceBytes : gvb.desc.sizeBytes) : 0u;
    const uint32_t fanIdxBytes = (prim == PrimitiveType::TriangleFan) ? (primCount * 3u * 4u) : 0u;
    const uint32_t stripIdxBytes = (isCaster && prim == PrimitiveType::TriangleStrip) ? (primCount * 3u * 4u) : 0u;
    const uint32_t cbBytes = DX12Pipeline::GetTransformCBSize() + DX12Pipeline::GetLightingCBSize() + DX12Pipeline::GetPixelCBSize();

    if (!EnsureUploadSpace(cbBytes + dynVbUploadBytes + fanIdxBytes + stripIdxBytes + 1024u)) return;

    QueuedCmd cmd{};
    if (deferred) {
        if (!PrepareDrawState(state, prim, cmd)) return;
    } else {
        if (!BindDrawState(state, prim)) return;
    }

    D3D12_VERTEX_BUFFER_VIEW vbv{};
    uint32_t drawStartVertex = startVertex;
    if (gvb.desc.isDynamic) {
        if (canSliceDyn) {
            auto alloc = AllocateUpload(sliceBytes, 16);
            if (!alloc.cpu) return;
            std::memcpy(alloc.cpu, gvb.cpuData.data() + startByte, sliceBytes);
            vbv = {alloc.gpuVA, sliceBytes, state.vertexStride};
            drawStartVertex = 0;
        } else {
            if (gvb.dirty || gvb.uploadedEpoch != m_uploadEpoch) {
                auto alloc = AllocateUpload(gvb.desc.sizeBytes, 16);
                if (!alloc.cpu) return;
                std::memcpy(alloc.cpu, gvb.cpuData.data(), gvb.desc.sizeBytes);
                gvb.frameGpuVA = alloc.gpuVA;
                gvb.uploadedEpoch = m_uploadEpoch;
                gvb.dirty = false;
            }
            vbv = {gvb.frameGpuVA, gvb.desc.sizeBytes, state.vertexStride};
        }
    } else if (gvb.gpuRes) {
        TransitionResource(gvb.gpuRes.Get(), gvb.state, D3D12_RESOURCE_STATE_GENERIC_READ);
        vbv = {gvb.gpuRes->GetGPUVirtualAddress(), gvb.desc.sizeBytes, state.vertexStride};
    }

    if (deferred) {
        cmd.vbv = vbv;
        if (prim == PrimitiveType::TriangleFan) {
            const uint32_t idxCount = primCount * 3;
            auto idxAlloc = AllocateUpload(idxCount * 4, 16);
            if (!idxAlloc.cpu) return;
            auto* indices = reinterpret_cast<uint32_t*>(idxAlloc.cpu);
            for (uint32_t i = 0; i < primCount; ++i) {
                indices[i * 3 + 0] = drawStartVertex;
                indices[i * 3 + 1] = drawStartVertex + i + 1;
                indices[i * 3 + 2] = drawStartVertex + i + 2;
            }
            cmd.hasIB = true;
            cmd.ibv = {idxAlloc.gpuVA, idxCount * 4, DXGI_FORMAT_R32_UINT};
            cmd.topology = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
            cmd.vertexOrIndexCount = idxCount;
            cmd.startVertexOrIndex = 0;
            cmd.baseVertex = 0;
        } else {
            cmd.hasIB = false;
            cmd.topology = ToD3D12Topology(prim);
            cmd.vertexOrIndexCount = vertCount;
            cmd.startVertexOrIndex = drawStartVertex;
            cmd.baseVertex = 0;
        }
        m_queuedCmds.push_back(cmd);

        if (isCaster && vbv.BufferLocation) {
            RTBuildItem item{};
            item.vbHandle     = gvb.desc.isDynamic ? 0 : vb;
            item.vbIsDynamic  = gvb.desc.isDynamic;
            item.vbGpuVA      = vbv.BufferLocation;
            item.vbSizeBytes  = vbv.SizeInBytes;
            item.vertexStride = vbv.StrideInBytes;
            item.world        = state.world;

            const Float4 texCol = GetTextureAvgColor(state.boundTextures[0]);
            item.albedoAndMetal = {
                texCol.x * state.material.diffuse.x,
                texCol.y * state.material.diffuse.y,
                texCol.z * state.material.diffuse.z,
                0.5f
            };
            item.emissiveAndPad  = state.material.emissive;
            item.centerAndRadius = {state.world.m[3][0], state.world.m[3][1], state.world.m[3][2], 10.0f};

            if (prim == PrimitiveType::TriangleStrip) {
                auto triAlloc = AllocateUpload(primCount * 3u * 4u, 16);
                if (triAlloc.cpu) {
                    auto* dst = reinterpret_cast<uint32_t*>(triAlloc.cpu);
                    uint32_t validTris = 0;
                    for (uint32_t k = 0; k < primCount; ++k) {
                        uint32_t i0 = drawStartVertex + k;
                        uint32_t i1 = (k & 1u) ? (drawStartVertex + k + 2u) : (drawStartVertex + k + 1u);
                        uint32_t i2 = (k & 1u) ? (drawStartVertex + k + 1u) : (drawStartVertex + k + 2u);
                        dst[validTris * 3 + 0] = i0;
                        dst[validTris * 3 + 1] = i1;
                        dst[validTris * 3 + 2] = i2;
                        ++validTris;
                    }
                    item.hasIB = true;
                    item.ibIsDynamic = true;
                    item.ibGpuVA = triAlloc.gpuVA;
                    item.ibSizeBytes = validTris * 12u;
                    item.index32 = true;
                    item.primCount = validTris;
                }
            } else {
                item.hasIB = false;
                item.startIndexOrVertex = drawStartVertex;
                item.primCount = primCount;
            }
            if (item.primCount > 0) {
                m_rtBuildItems.push_back(item);
            }
        } else {
            const uint32_t availVerts = (gvb.desc.isDynamic && state.vertexStride > 0)
                ? static_cast<uint32_t>(gvb.cpuData.size() / state.vertexStride)
                : 0u;
            TryRecordRTLightCandidate(prim, state, gvb.desc.isDynamic ? gvb.cpuData.data() : nullptr,
                                      availVerts, state.vertexStride, startVertex);
        }
    } else {
        m_cmdList->IASetVertexBuffers(0, 1, &vbv);

        if (prim == PrimitiveType::TriangleFan) {
            const uint32_t idxCount = primCount * 3;
            auto idxAlloc = AllocateUpload(idxCount * 4, 16);
            if (!idxAlloc.cpu) return;
            auto* indices = reinterpret_cast<uint32_t*>(idxAlloc.cpu);
            for (uint32_t i = 0; i < primCount; ++i) {
                indices[i * 3 + 0] = drawStartVertex;
                indices[i * 3 + 1] = drawStartVertex + i + 1;
                indices[i * 3 + 2] = drawStartVertex + i + 2;
            }
            D3D12_INDEX_BUFFER_VIEW ibv{idxAlloc.gpuVA, idxCount * 4, DXGI_FORMAT_R32_UINT};
            m_cmdList->IASetIndexBuffer(&ibv);
            m_cmdList->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            m_cmdList->DrawIndexedInstanced(idxCount, 1, 0, 0, 0);
        } else {
            m_cmdList->IASetPrimitiveTopology(ToD3D12Topology(prim));
            m_cmdList->DrawInstanced(vertCount, 1, drawStartVertex, 0);
        }
    }
    RecordDrawStats(prim, primCount, state.renderPass);
}

void DX12Backend::DrawIndexed(PrimitiveType prim, BufferHandle vb, BufferHandle ib, int32_t baseVertex, uint32_t startIndex, uint32_t primCount, const FFPState& state) {
    if (primCount == 0) return;
    if (state.renderPass == RenderPass::Scene3D && !m_overrides.show3D) return;
    if (state.renderPass == RenderPass::UI      && !m_overrides.showUI) return;

    auto vbIt = m_buffers.find(vb);
    auto ibIt = m_buffers.find(ib);
    if (vbIt == m_buffers.end() || ibIt == m_buffers.end()) return;
    auto& gvb = vbIt->second;
    auto& gib = ibIt->second;

    const bool deferred = m_rt.IsReady();
    const bool isCaster = IsRTCasterDraw(state, prim);

    const uint32_t idxCount = PrimCountToVertexCount(prim, primCount);
    const uint32_t ibElemBytes = gib.desc.index32Bit ? 4u : 2u;
    const bool hasValidIbCpu = (idxCount > 0) && !gib.cpuData.empty() &&
                               (static_cast<uint64_t>(startIndex) + idxCount) * ibElemBytes <= gib.cpuData.size();

    auto readRawIdx = [&](uint32_t pos) -> uint32_t {
        if (gib.desc.index32Bit) {
            uint32_t v = 0;
            std::memcpy(&v, gib.cpuData.data() + static_cast<size_t>(pos) * 4u, 4u);
            return v;
        }
        uint16_t v = 0;
        std::memcpy(&v, gib.cpuData.data() + static_cast<size_t>(pos) * 2u, 2u);
        return v;
    };

    bool canSliceVBAndIB = false;
    uint32_t minRawIdx = UINT32_MAX;
    int64_t minVert = 0;
    uint32_t sliceVbBytes = 0;
    uint32_t sliceIbBytes = 0;

    if (gvb.desc.isDynamic && state.vertexStride > 0 && hasValidIbCpu) {
        uint32_t maxRawIdx = 0;
        for (uint32_t k = 0; k < idxCount; ++k) {
            const uint32_t r = readRawIdx(startIndex + k);
            if (r < minRawIdx) minRawIdx = r;
            if (r > maxRawIdx) maxRawIdx = r;
        }
        minVert = static_cast<int64_t>(minRawIdx) + baseVertex;
        const int64_t maxVert = static_cast<int64_t>(maxRawIdx) + baseVertex;
        if (minVert >= 0 && maxVert >= minVert &&
            static_cast<uint64_t>(maxVert + 1) * state.vertexStride <= gvb.cpuData.size()) {
            const uint32_t sliceVertCount = static_cast<uint32_t>(maxVert - minVert + 1);
            sliceVbBytes = sliceVertCount * state.vertexStride;
            sliceIbBytes = idxCount * 4u;
            canSliceVBAndIB = true;
        }
    }

    const bool canSliceStaticVBOnlyIB = !canSliceVBAndIB && !gvb.desc.isDynamic && gib.desc.isDynamic && hasValidIbCpu;
    if (canSliceStaticVBOnlyIB) {
        sliceIbBytes = idxCount * ibElemBytes;
    }

    const uint32_t stripIdxBytes = (isCaster && (prim == PrimitiveType::TriangleStrip || baseVertex < 0))
        ? (primCount * 3u * 4u)
        : 0u;
    const uint32_t cbBytes = DX12Pipeline::GetTransformCBSize() + DX12Pipeline::GetLightingCBSize() + DX12Pipeline::GetPixelCBSize();
    const uint32_t uploadDataBytes = canSliceVBAndIB
        ? (sliceVbBytes + sliceIbBytes)
        : (canSliceStaticVBOnlyIB
            ? sliceIbBytes
            : ((gvb.desc.isDynamic ? gvb.desc.sizeBytes : 0u) + (gib.desc.isDynamic ? gib.desc.sizeBytes : 0u)));
    const uint32_t neededBytes = cbBytes + uploadDataBytes + stripIdxBytes + 1024u;
    if (!EnsureUploadSpace(neededBytes)) return;

    QueuedCmd cmd{};
    if (deferred) {
        if (!PrepareDrawState(state, prim, cmd)) return;
    } else {
        if (!BindDrawState(state, prim)) return;
    }

    auto getBufVA = [&](GPUBuffer& buf) -> D3D12_GPU_VIRTUAL_ADDRESS {
        if (buf.desc.isDynamic) {
            if (buf.dirty || buf.uploadedEpoch != m_uploadEpoch) {
                auto alloc = AllocateUpload(buf.desc.sizeBytes, 16);
                if (!alloc.cpu) return 0;
                std::memcpy(alloc.cpu, buf.cpuData.data(), buf.desc.sizeBytes);
                buf.frameGpuVA = alloc.gpuVA;
                buf.uploadedEpoch = m_uploadEpoch;
                buf.dirty = false;
            }
            return buf.frameGpuVA;
        }
        if (buf.gpuRes) {
            TransitionResource(buf.gpuRes.Get(), buf.state, D3D12_RESOURCE_STATE_GENERIC_READ);
            return buf.gpuRes->GetGPUVirtualAddress();
        }
        return 0;
    };

    D3D12_VERTEX_BUFFER_VIEW vbv{};
    D3D12_INDEX_BUFFER_VIEW  ibv{};
    int32_t  drawBaseVertex = baseVertex;
    uint32_t drawStartIndex = startIndex;
    bool     usedDynamicVBSlice = false;
    bool     usedDynamicIBSlice = false;

    if (canSliceVBAndIB) {
        auto vbAlloc = AllocateUpload(sliceVbBytes, 16);
        auto ibAlloc = AllocateUpload(sliceIbBytes, 16);
        if (!vbAlloc.cpu || !ibAlloc.cpu) return;

        std::memcpy(vbAlloc.cpu, gvb.cpuData.data() + static_cast<size_t>(minVert) * state.vertexStride, sliceVbBytes);
        auto* dstIdx = reinterpret_cast<uint32_t*>(ibAlloc.cpu);
        for (uint32_t k = 0; k < idxCount; ++k) {
            dstIdx[k] = readRawIdx(startIndex + k) - minRawIdx;
        }

        vbv = {vbAlloc.gpuVA, sliceVbBytes, state.vertexStride};
        ibv = {ibAlloc.gpuVA, sliceIbBytes, DXGI_FORMAT_R32_UINT};
        drawBaseVertex = 0;
        drawStartIndex = 0;
        usedDynamicVBSlice = true;
        usedDynamicIBSlice = true;
    } else if (canSliceStaticVBOnlyIB) {
        const D3D12_GPU_VIRTUAL_ADDRESS vbAddr = getBufVA(gvb);
        if (!vbAddr) return;
        auto ibAlloc = AllocateUpload(sliceIbBytes, 16);
        if (!ibAlloc.cpu) return;
        std::memcpy(ibAlloc.cpu, gib.cpuData.data() + static_cast<size_t>(startIndex) * ibElemBytes, sliceIbBytes);

        vbv = {vbAddr, gvb.desc.sizeBytes, state.vertexStride};
        ibv = {ibAlloc.gpuVA, sliceIbBytes, gib.desc.index32Bit ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT};
        drawStartIndex = 0;
        usedDynamicIBSlice = true;
    } else {
        const D3D12_GPU_VIRTUAL_ADDRESS vbAddr = getBufVA(gvb);
        const D3D12_GPU_VIRTUAL_ADDRESS ibAddr = getBufVA(gib);
        if (!vbAddr || !ibAddr) return;
        vbv = {vbAddr, gvb.desc.sizeBytes, state.vertexStride};
        ibv = {ibAddr, gib.desc.sizeBytes, gib.desc.index32Bit ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT};
    }

    if (deferred) {
        cmd.vbv = vbv;
        cmd.ibv = ibv;
        cmd.hasIB = true;
        cmd.topology = ToD3D12Topology(prim);
        cmd.vertexOrIndexCount = idxCount;
        cmd.startVertexOrIndex = drawStartIndex;
        cmd.baseVertex = drawBaseVertex;
        m_queuedCmds.push_back(cmd);

        if (isCaster) {
            RTBuildItem item{};
            item.vbHandle     = (gvb.desc.isDynamic || usedDynamicVBSlice) ? 0 : vb;
            item.vbIsDynamic  = gvb.desc.isDynamic || usedDynamicVBSlice;
            item.vbGpuVA      = vbv.BufferLocation;
            item.vbSizeBytes  = vbv.SizeInBytes;
            item.vertexStride = state.vertexStride;
            item.world        = state.world;

            const Float4 texCol = GetTextureAvgColor(state.boundTextures[0]);
            item.albedoAndMetal = {
                texCol.x * state.material.diffuse.x,
                texCol.y * state.material.diffuse.y,
                texCol.z * state.material.diffuse.z,
                0.5f
            };
            item.emissiveAndPad  = state.material.emissive;
            item.centerAndRadius = {state.world.m[3][0], state.world.m[3][1], state.world.m[3][2], 10.0f};

            if ((prim == PrimitiveType::TriangleStrip || drawBaseVertex < 0) && hasValidIbCpu) {
                auto readExpandedIdx = [&](uint32_t k) -> int32_t {
                    const uint32_t raw = readRawIdx(startIndex + k);
                    if (usedDynamicVBSlice) {
                        return static_cast<int32_t>(raw - minRawIdx);
                    }
                    return static_cast<int32_t>(raw) + baseVertex;
                };

                auto triAlloc = AllocateUpload(primCount * 3u * 4u, 16);
                if (triAlloc.cpu) {
                    auto* dst = reinterpret_cast<uint32_t*>(triAlloc.cpu);
                    uint32_t validTris = 0;
                    for (uint32_t k = 0; k < primCount; ++k) {
                        int32_t i0 = 0, i1 = 0, i2 = 0;
                        if (prim == PrimitiveType::TriangleStrip) {
                            i0 = readExpandedIdx(k);
                            i1 = readExpandedIdx(k + ((k & 1u) ? 2u : 1u));
                            i2 = readExpandedIdx(k + ((k & 1u) ? 1u : 2u));
                        } else {
                            i0 = readExpandedIdx(k * 3u + 0u);
                            i1 = readExpandedIdx(k * 3u + 1u);
                            i2 = readExpandedIdx(k * 3u + 2u);
                        }
                        if (i0 >= 0 && i1 >= 0 && i2 >= 0 && i0 != i1 && i1 != i2 && i2 != i0) {
                            dst[validTris * 3 + 0] = static_cast<uint32_t>(i0);
                            dst[validTris * 3 + 1] = static_cast<uint32_t>(i1);
                            dst[validTris * 3 + 2] = static_cast<uint32_t>(i2);
                            ++validTris;
                        }
                    }
                    item.hasIB = true;
                    item.ibIsDynamic = true;
                    item.ibGpuVA = triAlloc.gpuVA;
                    item.ibSizeBytes = validTris * 12u;
                    item.index32 = true;
                    item.startIndexOrVertex = 0;
                    item.baseVertex = 0;
                    item.primCount = validTris;
                }
            } else if (drawBaseVertex >= 0) {
                item.hasIB = true;
                item.ibHandle = (gib.desc.isDynamic || usedDynamicIBSlice) ? 0 : ib;
                item.ibIsDynamic = gib.desc.isDynamic || usedDynamicIBSlice;
                item.ibGpuVA = ibv.BufferLocation;
                item.ibSizeBytes = ibv.SizeInBytes;
                item.index32 = (ibv.Format == DXGI_FORMAT_R32_UINT);
                item.startIndexOrVertex = drawStartIndex;
                item.baseVertex = drawBaseVertex;
                item.primCount = primCount;
            }
            if (item.primCount > 0) {
                m_rtBuildItems.push_back(item);
            }
        } else {
            if (usedDynamicVBSlice && state.vertexStride > 0) {
                const uint32_t sliceVerts = sliceVbBytes / state.vertexStride;
                TryRecordRTLightCandidate(prim, state, gvb.cpuData.data() + static_cast<size_t>(minVert) * state.vertexStride,
                                          sliceVerts, state.vertexStride, 0u);
            } else {
                const uint32_t availVerts = (gvb.desc.isDynamic && state.vertexStride > 0)
                    ? static_cast<uint32_t>(gvb.cpuData.size() / state.vertexStride)
                    : 0u;
                TryRecordRTLightCandidate(prim, state, gvb.desc.isDynamic ? gvb.cpuData.data() : nullptr,
                                          availVerts, state.vertexStride, baseVertex >= 0 ? static_cast<uint32_t>(baseVertex) : 0u);
            }
        }
    } else {
        m_cmdList->IASetVertexBuffers(0, 1, &vbv);
        m_cmdList->IASetIndexBuffer(&ibv);
        m_cmdList->IASetPrimitiveTopology(ToD3D12Topology(prim));
        m_cmdList->DrawIndexedInstanced(idxCount, 1, drawStartIndex, drawBaseVertex, 0);
    }
    RecordDrawStats(prim, primCount, state.renderPass);
}

void DX12Backend::DrawUser(PrimitiveType prim, const void* vdata, uint32_t vcount, uint32_t stride, const void* idata, uint32_t icount, bool index32, const FFPState& state) {
    if (!vdata || vcount == 0 || stride == 0) return;
    if (state.renderPass == RenderPass::Scene3D && !m_overrides.show3D) return;
    if (state.renderPass == RenderPass::UI      && !m_overrides.showUI) return;

    const bool deferred = m_rt.IsReady();
    const bool isCaster = IsRTCasterDraw(state, prim);

    const uint32_t vbBytes = vcount * stride;
    const uint32_t idxBytes = (idata && icount > 0) ? (icount * (index32 ? 4u : 2u)) : 0u;
    const uint32_t fanBytes = (!idata && prim == PrimitiveType::TriangleFan && vcount >= 3) ? ((vcount - 2) * 3u * 2u) : 0u;
    const uint32_t approxTris = (idata && icount >= 3)
        ? ((prim == PrimitiveType::TriangleList) ? (icount / 3u) : (icount - 2u))
        : ((vcount >= 3) ? ((prim == PrimitiveType::TriangleList) ? (vcount / 3u) : (vcount - 2u)) : 0u);
    const uint32_t stripIdxBytes = (isCaster && prim == PrimitiveType::TriangleStrip && approxTris > 0)
        ? (approxTris * 3u * 4u)
        : 0u;
    const uint32_t cbBytes = DX12Pipeline::GetTransformCBSize() + DX12Pipeline::GetLightingCBSize() + DX12Pipeline::GetPixelCBSize();
    if (!EnsureUploadSpace(cbBytes + vbBytes + idxBytes + fanBytes + stripIdxBytes + 1024u)) return;

    QueuedCmd cmd{};
    if (deferred) {
        if (!PrepareDrawState(state, prim, cmd)) return;
    } else {
        if (!BindDrawState(state, prim)) return;
    }

    auto vbAlloc = AllocateUpload(vbBytes, 16);
    if (!vbAlloc.cpu) return;
    std::memcpy(vbAlloc.cpu, vdata, vbBytes);

    D3D12_VERTEX_BUFFER_VIEW vbv{vbAlloc.gpuVA, vbBytes, stride};
    D3D12_INDEX_BUFFER_VIEW ibv{};
    bool hasIB = false;
    D3D_PRIMITIVE_TOPOLOGY topo = ToD3D12Topology(prim);
    uint32_t drawCount = vcount;
    uint32_t primCount = 0;

    if (idata && icount > 0) {
        auto ibAlloc = AllocateUpload(idxBytes, 16);
        if (!ibAlloc.cpu) return;
        std::memcpy(ibAlloc.cpu, idata, idxBytes);
        ibv = {ibAlloc.gpuVA, idxBytes, index32 ? DXGI_FORMAT_R32_UINT : DXGI_FORMAT_R16_UINT};
        hasIB = true;
        drawCount = icount;
        primCount = (prim == PrimitiveType::TriangleList) ? (icount / 3) : (icount > 2 ? icount - 2 : 0);
    } else if (prim == PrimitiveType::TriangleFan) {
        if (vcount < 3) return;
        primCount = vcount - 2;
        const uint32_t idxCount = primCount * 3;
        auto ibAlloc = AllocateUpload(idxCount * 2, 16);
        if (!ibAlloc.cpu) return;
        auto* fan = reinterpret_cast<uint16_t*>(ibAlloc.cpu);
        for (uint32_t i = 0; i < primCount; ++i) {
            fan[i * 3 + 0] = 0;
            fan[i * 3 + 1] = static_cast<uint16_t>(i + 1);
            fan[i * 3 + 2] = static_cast<uint16_t>(i + 2);
        }
        ibv = {ibAlloc.gpuVA, idxCount * 2, DXGI_FORMAT_R16_UINT};
        hasIB = true;
        topo = D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST;
        drawCount = idxCount;
    } else {
        switch (prim) {
        case PrimitiveType::PointList:     primCount = vcount; break;
        case PrimitiveType::LineList:      primCount = vcount / 2; break;
        case PrimitiveType::LineStrip:     primCount = vcount > 1 ? vcount - 1 : 0; break;
        case PrimitiveType::TriangleList:  primCount = vcount / 3; break;
        case PrimitiveType::TriangleStrip: primCount = vcount > 2 ? vcount - 2 : 0; break;
        default: break;
        }
    }

    if (deferred) {
        cmd.vbv = vbv;
        cmd.ibv = ibv;
        cmd.hasIB = hasIB;
        cmd.topology = topo;
        cmd.vertexOrIndexCount = drawCount;
        cmd.startVertexOrIndex = 0;
        cmd.baseVertex = 0;
        m_queuedCmds.push_back(cmd);

        if (isCaster && primCount > 0) {
            RTBuildItem item{};
            item.vbIsDynamic  = true;
            item.vbGpuVA      = vbAlloc.gpuVA;
            item.vbSizeBytes  = vbBytes;
            item.vertexStride = stride;
            item.world        = state.world;

            const Float4 texCol = GetTextureAvgColor(state.boundTextures[0]);
            item.albedoAndMetal = {
                texCol.x * state.material.diffuse.x,
                texCol.y * state.material.diffuse.y,
                texCol.z * state.material.diffuse.z,
                0.5f
            };
            item.emissiveAndPad  = state.material.emissive;
            item.centerAndRadius = {state.world.m[3][0], state.world.m[3][1], state.world.m[3][2], 10.0f};

            if (prim == PrimitiveType::TriangleStrip) {
                auto readUserIdx = [&](uint32_t pos) -> uint32_t {
                    if (!idata) return pos;
                    if (index32) return static_cast<const uint32_t*>(idata)[pos];
                    return static_cast<const uint16_t*>(idata)[pos];
                };
                auto triAlloc = AllocateUpload(primCount * 3u * 4u, 16);
                if (triAlloc.cpu) {
                    auto* dst = reinterpret_cast<uint32_t*>(triAlloc.cpu);
                    uint32_t validTris = 0;
                    for (uint32_t k = 0; k < primCount; ++k) {
                        uint32_t i0 = readUserIdx(k);
                        uint32_t i1 = readUserIdx(k + ((k & 1u) ? 2u : 1u));
                        uint32_t i2 = readUserIdx(k + ((k & 1u) ? 1u : 2u));
                        if (i0 != i1 && i1 != i2 && i2 != i0) {
                            dst[validTris * 3 + 0] = i0;
                            dst[validTris * 3 + 1] = i1;
                            dst[validTris * 3 + 2] = i2;
                            ++validTris;
                        }
                    }
                    item.hasIB = true;
                    item.ibIsDynamic = true;
                    item.ibGpuVA = triAlloc.gpuVA;
                    item.ibSizeBytes = validTris * 12u;
                    item.index32 = true;
                    item.primCount = validTris;
                }
            } else {
                item.hasIB = hasIB;
                item.ibIsDynamic = true;
                item.ibGpuVA = ibv.BufferLocation;
                item.ibSizeBytes = ibv.SizeInBytes;
                item.index32 = index32;
                item.primCount = primCount;
            }
            if (item.primCount > 0) {
                m_rtBuildItems.push_back(item);
            }
        } else {
            TryRecordRTLightCandidate(prim, state, vdata, vcount, stride, 0u);
        }
    } else {
        m_cmdList->IASetVertexBuffers(0, 1, &vbv);
        if (hasIB) {
            m_cmdList->IASetIndexBuffer(&ibv);
        }
        m_cmdList->IASetPrimitiveTopology(topo);
        if (hasIB) {
            m_cmdList->DrawIndexedInstanced(drawCount, 1, 0, 0, 0);
        } else {
            m_cmdList->DrawInstanced(drawCount, 1, 0, 0);
        }
    }
    RecordDrawStats(prim, primCount, state.renderPass);
}

void DX12Backend::EndFrameAndPresent(const std::function<void()>& overlayCallback) {
    EnsureCommandListOpen();

    if (m_rt.IsReady()) {
        FlushQueuedDraws(true);
        m_stats.dxrTier         = m_dxrTier;
        m_stats.rtBlasCount     = m_rt.GetCachedBlasCount();
        m_stats.rtTlasInstances = m_frameTlasInstances;
        m_stats.rtDynamicLights = m_frameDynLights;
    } else {
        m_stats.dxrTier         = 0;
        m_stats.rtBlasCount     = 0;
        m_stats.rtTlasInstances = 0;
        m_stats.rtDynamicLights = 0;
    }

    const uint32_t bbIdx = m_swapChain->GetCurrentBackBufferIndex();
    ID3D12Resource* backBuffer = m_backBuffers[bbIdx].Get();
    const D3D12_CPU_DESCRIPTOR_HANDLE bbRtv = GetRtvCpu(bbIdx);

    if (m_postProcess.IsReady() && m_hdrTex) {
        if (m_msaaSamples > 1 && m_hdrMsaaTex) {
            TransitionResource(m_hdrMsaaTex.Get(), m_hdrMsaaState, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
            TransitionResource(m_hdrTex.Get(),     m_hdrState,     D3D12_RESOURCE_STATE_RESOLVE_DEST);
            m_cmdList->ResolveSubresource(m_hdrTex.Get(), 0, m_hdrMsaaTex.Get(), 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
            TransitionResource(m_hdrTex.Get(),     m_hdrState,     D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        } else {
            TransitionResource(m_hdrTex.Get(), m_hdrState, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }

        TransitionResource(backBuffer, m_backBufferStates[bbIdx], D3D12_RESOURCE_STATE_RENDER_TARGET);
        ID3D12DescriptorHeap* heaps[1] = { m_srvHeap.Get() };
        m_cmdList->SetDescriptorHeaps(1, heaps);
        m_postProcess.Execute(m_cmdList.Get(), GetSrvGpu(kSlotHdrSrv), bbRtv, m_width, m_height, m_overrides);
    } else {
        TransitionResource(backBuffer, m_backBufferStates[bbIdx], D3D12_RESOURCE_STATE_RENDER_TARGET);
    }

    if (overlayCallback) {
        m_cmdList->OMSetRenderTargets(1, &bbRtv, FALSE, nullptr);
        D3D12_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(m_width), static_cast<float>(m_height), 0.0f, 1.0f};
        D3D12_RECT rc{0, 0, static_cast<LONG>(m_width), static_cast<LONG>(m_height)};
        m_cmdList->RSSetViewports(1, &vp);
        m_cmdList->RSSetScissorRects(1, &rc);
        ID3D12DescriptorHeap* heaps[1] = { m_srvHeap.Get() };
        m_cmdList->SetDescriptorHeaps(1, heaps);
        overlayCallback();
    }

    TransitionResource(backBuffer, m_backBufferStates[bbIdx], D3D12_RESOURCE_STATE_PRESENT);

    m_cmdList->Close();
    m_cmdListOpen = false;
    ID3D12CommandList* lists[] = { m_cmdList.Get() };
    m_cmdQueue->ExecuteCommandLists(1, lists);

    UINT syncInterval = m_overrides.vsync ? 1u : 0u;
    UINT presentFlags = (!m_overrides.vsync && m_allowTearing) ? DXGI_PRESENT_ALLOW_TEARING : 0u;
    m_swapChain->Present(syncInterval, presentFlags);

    m_frames[m_frameIdx].fenceValue = ++m_fenceValue;
    m_cmdQueue->Signal(m_fence.Get(), m_fenceValue);

    m_frameIdx = (m_frameIdx + 1) % kFrameCount;
    m_totalFrames++;
    ++m_uploadEpoch;

    if (m_overrides.msaaSamples != m_requestedMsaaSamples) {
        WaitForGpu();
        RecreateSceneTargets(m_width, m_height);
    }

    EnsureCommandListOpen();

    auto now = std::chrono::steady_clock::now();
    float dt = std::chrono::duration<float>(now - m_lastFrameTime).count();
    m_lastFrameTime = now;
    m_fpsAccum += dt;
    m_fpsFrames++;
    if (m_fpsAccum >= 0.25f) {
        m_stats.fps = static_cast<float>(m_fpsFrames) / m_fpsAccum;
        m_stats.frameMs = (m_fpsAccum / static_cast<float>(m_fpsFrames)) * 1000.0f;
        m_fpsAccum = 0.0f;
        m_fpsFrames = 0;
    }

    {
        std::lock_guard<std::mutex> lock(m_texMutex);
        m_stats.activeTextureCount = static_cast<uint32_t>(m_textures.size());
    }
}

void DX12Backend::EndFrameHeadless(uint64_t waitClientFenceVal, uint64_t& outHostSignalFenceVal) {
    outHostSignalFenceVal = 0;
    if (!m_headless || !m_sharedOutputTex) return;

    EnsureCommandListOpen();

    if (m_rt.IsReady()) {
        FlushQueuedDraws(true);
        m_stats.dxrTier         = m_dxrTier;
        m_stats.rtBlasCount     = m_rt.GetCachedBlasCount();
        m_stats.rtTlasInstances = m_frameTlasInstances;
        m_stats.rtDynamicLights = m_frameDynLights;
    } else {
        m_stats.dxrTier         = 0;
        m_stats.rtBlasCount     = 0;
        m_stats.rtTlasInstances = 0;
        m_stats.rtDynamicLights = 0;
    }

    if (waitClientFenceVal > 0 && m_sharedFence) {
        m_cmdQueue->Wait(m_sharedFence.Get(), waitClientFenceVal);
    }

    const D3D12_CPU_DESCRIPTOR_HANDLE outRtv = GetRtvCpu(0);
    if (m_postProcess.IsReady() && m_hdrTex) {
        if (m_msaaSamples > 1 && m_hdrMsaaTex) {
            TransitionResource(m_hdrMsaaTex.Get(), m_hdrMsaaState, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
            TransitionResource(m_hdrTex.Get(),     m_hdrState,     D3D12_RESOURCE_STATE_RESOLVE_DEST);
            m_cmdList->ResolveSubresource(m_hdrTex.Get(), 0, m_hdrMsaaTex.Get(), 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
            TransitionResource(m_hdrTex.Get(),     m_hdrState,     D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        } else {
            TransitionResource(m_hdrTex.Get(), m_hdrState, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        }

        TransitionResource(m_sharedOutputTex.Get(), m_sharedOutputState, D3D12_RESOURCE_STATE_RENDER_TARGET);
        ID3D12DescriptorHeap* heaps[1] = { m_srvHeap.Get() };
        m_cmdList->SetDescriptorHeaps(1, heaps);
        m_postProcess.Execute(m_cmdList.Get(), GetSrvGpu(kSlotHdrSrv), outRtv, m_width, m_height, m_overrides);
    }

    TransitionResource(m_sharedOutputTex.Get(), m_sharedOutputState, D3D12_RESOURCE_STATE_COMMON);

    m_cmdList->Close();
    m_cmdListOpen = false;
    ID3D12CommandList* lists[] = { m_cmdList.Get() };
    m_cmdQueue->ExecuteCommandLists(1, lists);

    m_frames[m_frameIdx].fenceValue = ++m_fenceValue;
    m_cmdQueue->Signal(m_fence.Get(), m_fenceValue);

    if (m_sharedFence) {
        const uint64_t base = (waitClientFenceVal > m_sharedFenceValue) ? waitClientFenceVal : m_sharedFenceValue;
        m_sharedFenceValue = base + 1;
        outHostSignalFenceVal = m_sharedFenceValue;
        m_cmdQueue->Signal(m_sharedFence.Get(), m_sharedFenceValue);
    }

    m_frameIdx = (m_frameIdx + 1) % kFrameCount;
    m_totalFrames++;
    ++m_uploadEpoch;

    if (m_overrides.msaaSamples != m_requestedMsaaSamples) {
        WaitForGpu();
        RecreateSceneTargets(m_width, m_height);
    }

    EnsureCommandListOpen();

    auto now = std::chrono::steady_clock::now();
    float dt = std::chrono::duration<float>(now - m_lastFrameTime).count();
    m_lastFrameTime = now;
    m_fpsAccum += dt;
    m_fpsFrames++;
    if (m_fpsAccum >= 0.25f) {
        m_stats.fps = static_cast<float>(m_fpsFrames) / m_fpsAccum;
        m_stats.frameMs = (m_fpsAccum / static_cast<float>(m_fpsFrames)) * 1000.0f;
        m_fpsAccum = 0.0f;
        m_fpsFrames = 0;
    }

    {
        std::lock_guard<std::mutex> lock(m_texMutex);
        m_stats.activeTextureCount = static_cast<uint32_t>(m_textures.size());
    }
}

FrameStats DX12Backend::GetStats() const {
    return m_stats;
}

std::vector<TextureInfoEntry> DX12Backend::GetTextureList() const {
    std::lock_guard<std::mutex> lock(m_texMutex);
    std::vector<TextureInfoEntry> list;
    list.reserve(m_textures.size());
    for (const auto& [h, gt] : m_textures) {
        list.push_back({h, gt.desc.width, gt.desc.height, gt.desc.mipLevels, gt.desc.format, gt.desc.debugName});
    }
    std::sort(list.begin(), list.end(), [](const TextureInfoEntry& a, const TextureInfoEntry& b) {
        return a.handle < b.handle;
    });
    return list;
}

bool DX12Backend::InitImGui() {
#if defined(SW_DX12_HEADLESS_HOST)
    return false;
#else
    if (!m_device || !m_cmdQueue || !m_srvHeap) return false;
    ImGui_ImplDX12_InitInfo info{};
    info.Device = m_device.Get();
    info.CommandQueue = m_cmdQueue.Get();
    info.NumFramesInFlight = kFrameCount;
    info.RTVFormat = DXGI_FORMAT_B8G8R8A8_UNORM;
    info.DSVFormat = DXGI_FORMAT_UNKNOWN;
    info.SrvDescriptorHeap = m_srvHeap.Get();
    info.UserData = this;
    info.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo* initInfo,
                                   D3D12_CPU_DESCRIPTOR_HANDLE* outCpu,
                                   D3D12_GPU_DESCRIPTOR_HANDLE* outGpu) {
        auto* self = static_cast<DX12Backend*>(initInfo->UserData);
        *outCpu = self->GetSrvCpu(kSlotImGuiFont);
        *outGpu = self->GetSrvGpu(kSlotImGuiFont);
    };
    info.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE) {};

    m_imguiInitialized = ImGui_ImplDX12_Init(&info);
    return m_imguiInitialized;
#endif
}

void DX12Backend::ShutdownImGui() {
#if !defined(SW_DX12_HEADLESS_HOST)
    if (m_imguiInitialized) {
        WaitForGpu();
        ImGui_ImplDX12_Shutdown();
        m_imguiInitialized = false;
    }
#endif
}

void DX12Backend::BeginImGuiFrame() {
#if !defined(SW_DX12_HEADLESS_HOST)
    if (m_imguiInitialized) {
        ImGui_ImplDX12_NewFrame();
    }
#endif
}

void DX12Backend::RenderImGuiDrawData(void* drawData) {
#if !defined(SW_DX12_HEADLESS_HOST)
    if (m_imguiInitialized && drawData && m_cmdList) {
        ImGui_ImplDX12_RenderDrawData(static_cast<ImDrawData*>(drawData), m_cmdList.Get());
    }
#else
    (void)drawData;
#endif
}

} // namespace sw
