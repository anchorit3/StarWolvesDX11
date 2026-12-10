# AGENTS.md — StarWolvesDX11 (`DX12 + Hardware DXR 1.1`)

Guide for AI coding assistants working in this repository.

## 1. Project Overview
- **Goal**: Modern **DirectX 9 -> DirectX 12 + Hardware DXR Tier 1.1** (plus in-process DX12 and DX11 fallbacks) proxy renderer (`d3d9.dll`) for the **Star Wolves** trilogy without modifying game executables or `DATA\Data.dat`.
- **Dual-Architecture Design**:
  - **x86 (`build\d3d9.dll`)**: Injected into the 32-bit game via D3D9 proxy; implements FFP capture, selective `.dds` texture overrides, trilogy `EngineHooks`, Dear ImGui (`F11`) overlay input capture, and serializes draw/resource commands into 64 MB shared-memory IPC (`BridgeProtocol.h`).
  - **x64 (`build64\sw_dx12_host64.exe`)**: Out-of-process 64-bit DX12 presenter (`DX12_64`, default) launched alongside the game because 32-bit GPU drivers report `RaytracingTier = 0`. Executes hardware DXR 1.1 inline `RayQuery` (RT shadows, RTAO, RT hull reflections, RT dynamic lights), RGBA16F HDR, Karis Bloom, and MSAA, sharing output back to the game window.

## 2. Supported Games & PE Profiles (`src/hooks/EngineHooks.cpp`)
| Game | Executable | `TimeDateStamp` | `SizeOfImage` | Notes |
| --- | --- | --- | --- | --- |
| Star Wolves (2004) | `StarWolves.exe` | `0x430EFB16` | `0x00312000` | Static offsets; `Layer 0x17` `+0x1C` fix |
| Star Wolves 2 (2006) | `Star Wolves 2.exe` | `0x464AACAD` | `0x003EE000` | Static offsets; `RenderAllLayers` hooked at call site `0x00406ADF`; `Layer 0x17` fix |
| Star Wolves 3: Civil War (2009) | `sw3cw.exe` | `0x4B9BC98D` | `0x0046A000` | SteamStub-packed; deferred runtime signature scan triggered on `Direct3DCreate9`; never patch `Layer 0x17` |

## 3. Build & Packaging Commands
Run from repo root on Windows with Visual Studio C++ x86/x64 tools, CMake, and Windows 10 SDK (`dxcompiler.dll`/`dxil.dll`):
```bat
scripts\build.bat                 :: Builds x86 build\d3d9.dll AND x64 build64\sw_dx12_host64.exe
scripts\package_release.bat vX.Y.Z :: Creates dist\StarWolvesDX12_DXR_vX.Y.Z.zip with SHA-256
scripts\deploy.bat                :: Copies build outputs to detected/configured game dir (via sw_dx11 or game_path.txt)
```

## 4. Non-Negotiable Invariants
1. **Always preserve the x87 FPU Control Word (`_PC_53`)**: 32-bit Star Wolves uses ODE 64-bit double physics; DirectX runtime calls default to 24-bit precision if `D3DCREATE_FPU_PRESERVE` or `_control87` isn't maintained, causing `1.#QNAN0` physics crashes. `ProxyDevice9::ApplyD3D9FPUState()` must remain intact across `CreateDevice`, `Reset`, and frame boundaries.
2. **Never statically hardcode local user paths**: Use portable detection or `game_path.txt` (gitignored).
3. **Keep `SW3` hooks deferred**: Never scan/patch `sw3cw.exe` `.text` in `DllMain`; SteamStub hasn't unpacked `.text` yet (`Direct3DCreate9` triggers `PerformDeferredSw3Scan`).
4. **Never leave `dxgi.dll` proxies in the game directory**: Bundled DXVK `dxgi.dll` breaks DX12 swapchain creation.
5. **Tactical 3D UI Separation**: Keep `ship_selection.dds` / order lines / HUD overlays out of RT dynamic light emitters and HDR additive bloom boost.
6. **Decoupled from `StarWolvesMP`**: Keep `StarWolvesDX11` strictly independent of the multiplayer mod repo.

## 5. Repository Map & Further Reading
- **[docs/AI_KNOWLEDGE_BASE.md](docs/AI_KNOWLEDGE_BASE.md)** — Subsystem deep-dives, verified trilogy RE offsets, solved GPU/input/IPC bugs, and release timeline (`v1.0.0`..`v1.1.2`).
- **[README.md](README.md)** — Feature overview, INI reference (`sw_dx11.ini`), HD `.dds` pack instructions.
- Key source folders: `src/d3d9/`, `src/ipc/BridgeProtocol.h`, `src/host64/`, `src/dx12/`, `src/dx11/`, `src/hooks/`, `src/ui/`, `shaders/`.
