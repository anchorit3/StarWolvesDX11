# StarWolvesDX11 (DX12 + Hardware DXR 1.1)

A dual-architecture **DirectX 9 -> DirectX 12 + Hardware DXR 1.1** (with 32-bit DX12 and DX11 fallbacks) proxy renderer (`d3d9.dll` + 64-bit out-of-process `sw_dx12_host64.exe` bridge) for **Star Wolves (2004)**, **Star Wolves 2 (2006)**, and **Star Wolves 3: Civil War (2009)**.

Because 32-bit x86 GPU drivers intentionally disable hardware DirectX Raytracing (`RaytracingTier = 0`), StarWolvesDX11 includes an out-of-process **64-bit DX12/DXR host (`dx12_host64\sw_dx12_host64.exe`)** communicating over 64 MB shared memory IPC + GPU Shared NT handles while keeping the game's native window, Steam Overlay, Alt+Tab, and Dear ImGui (`F11`) overlay intact.

## Features

- **Triple Backend with Automatic Fallback (`DX12_64` -> `DX12` -> `DX11`)**:
  - `DX12_64` *(default)*: 64-bit out-of-process DX12 renderer unlocking **hardware DXR Tier 1.1** (`RayQuery` SM 6.5 DXIL) via `dx12_host64\sw_dx12_host64.exe`.
  - `DX12`: In-process 32-bit DirectX 12 renderer (`dxcompiler.dll` SM 6.5 DXIL with D3DCompile SM 5.0 fallback).
  - `DX11`: DirectX 11 proxy renderer built on the shared `IRenderBackend` RHI.
- **Hardware DXR Tier 1.1 Inline Ray Tracing** ([shaders/ffp_uber.hlsl](shaders/ffp_uber.hlsl)):
  - Same-frame GPU BLAS cache (persistent for static meshes + transient arena for dynamic geometry) and single-frame TLAS construction (with deferred same-frame draw replay and automatic mid-frame buffer slicing).
  - **RT Shadows**: Soft multi-sample hardware-traced shadows with IGN dithering.
  - **RTAO (Ray-Traced Ambient Occlusion)**: Cosine-weighted hemisphere AO in ship hull crevices and joints.
  - **RT Hull Reflections**: Hardware-traced Fresnel reflections between ships, structures, and space light glints.
  - **RT Dynamic Lights**: Up to 16 clustered, shadow-casting dynamic point lights automatically extracted from physical emitters (lasers, plasma bolts, engine thrusters, explosions, shields), with 3D tactical selection rings (`ship_selection.dds`, waypoints, order lines) cleanly excluded.
  - **RT Debug View**: Live inspection modes (`Shadows Only`, `RTAO Only`, `RT Reflections Only`, `RT Dynamic Lights Only`) in **F11**.
- **Per-Pixel Lighting & Material Remaster** ([shaders/ffp_uber.hlsl](shaders/ffp_uber.hlsl)):
  - Per-pixel Blinn-Phong lighting (up to 8 D3D9 lights), Fresnel metallic specular, wrap Fresnel rim-lighting, and screen-space surface-gradient procedural micro-bump mapping.
- **RGBA16F HDR, Bloom, Tone Mapping & Hardware MSAA** ([shaders/post_hdr_bloom.hlsl](shaders/post_hdr_bloom.hlsl)):
  - Offscreen `RGBA16F` scene buffer with configurable hardware **MSAA** (`1x`, `2x`, `4x`, `8x`) toggled live in **F11**.
  - 5-level `R11G11B10F` Karis-filtered Bloom chain + `AdditiveHDRBoost` gated to physical 3D effects (lasers/engines/explosions) so tactical rings and HUD lines stay crisp.
  - Selectable **ACES Filmic**, **Reinhard Luminance**, or **Neutral** tone mapping with INI persistence.
- **Selective HD `.dds` Texture Overrides**:
  - Replace any subset of game textures from a loose override folder (configured via `TextureOverrideDir`, default `textures_hd\`) without modifying `DATA\Data.dat`.
  - Supports DX10 (`BC1`/`BC2`/`BC3`/`BC7`, including `_SRGB`, NPOT dimensions, full mipmap chains) and legacy `DXT1`/`DXT3`/`DXT5`/`BGRA8` `.dds` packs; any missing texture automatically falls back to the original game asset.
- **Native 4K Borderless Fullscreen & Independent UI Scaling**:
  - `Per-Monitor DPI Aware v2` + DXGI Flip Model (`DXGI_SWAP_EFFECT_FLIP_DISCARD`, tearing support).
  - Decouples physical 3D rendering resolution (`3840x2160` on 4K displays, or custom `RenderWidth`/`RenderHeight`) from the virtual UI/mouse coordinate space (`UIScale=0.0` auto-calculates `physH / 1080.0`, i.e., `2.0x` -> `1920x1080` virtual at 4K).
  - Unlocks all 32-bit monitor resolutions directly in the game's native **Options** menu (`SW1`, `SW2` & `SW3`) and syncs changes live with `sw_dx11.ini`.
  - Converts `DISCL_EXCLUSIVE` to `DISCL_NONEXCLUSIVE` in Borderless mode (`SW1`, `SW2` & `SW3`) for smooth Alt+Tab, and preserves the game's x87 FPU control word (`_PC_53`) across all backend/Present boundaries so 64-bit ODE physics never breaks with `1.#QNAN0`.
- **Built-in Engine Bugfix (`Layer 0x17`) & Trilogy Runtime Hooking**:
  - Automatically detects **Star Wolves (2004)** (`StarWolves.exe`), **Star Wolves 2 (2006)** (`Star Wolves 2.exe`), and **Star Wolves 3: Civil War (2009)** (`sw3cw.exe`).
  - Hooks the `Layer 0x17` constructor on **SW1** and **SW2** to initialize the uninitialized `m_bUpdate` flag (`+0x1C`), fixing frozen lasers/projectiles without compatibility mode.
  - Performs a deferred runtime hook scan for **Star Wolves 3: Civil War** after SteamStub unpacks `.text` in RAM (triggered on `Direct3DCreate9`).
- **High-Polling-Rate Mouse/Keyboard Fix & Smooth High-FPS Cursor (`[Input]`)**:
  - Universally expands DirectInput8 `DIPROP_BUFFERSIZE` from `64`/`16` to `2048` events, drains & coalesces consecutive mouse axis deltas (preserving exact click/key ordering), and normalizes `DI_BUFFEROVERFLOW` (`0x1`) to `S_OK` so `1000 Hz+` mice never lag, drift, or drop clicks/keypresses across **SW1**, **SW2**, and **SW3**.
  - Updates the original in-game cursor smoothly every rendered frame (decoupled from the ~30 Hz logic tick) in both Borderless and Windowed modes without altering 30 Hz game timing or breaking RMB/MMB camera rotation.
- **Dear ImGui Debug Overlay (`F11`)**:
  - Press **F11** for a compact overlay organized into collapsible sections (`Display & UI Scaling`, `Input & Mouse Fix`, `Ray Tracing`, `HDR & Bloom`, `Lighting & Materials`, `HD Texture Overrides`, `Render & Pass Debug`, `Texture Inspector`, and `Recent Logs`) with live input fix and DXR 1.1 diagnostics.
  - Hold **Shift** while the overlay is open to interact with ImGui; click-through when Shift is not held.
  - Includes universal `DirectInput8` COM fallback (`DISCL_NONEXCLUSIVE` + mouse click swallowing) and Win32 cursor/wheel fallback so **Shift + F11** clicking works seamlessly across all three games (including `sw3cw.exe`).

## Supported Games

| Game | Executable | Features & Fixes |
| --- | --- | --- |
| **Star Wolves (2004)** | `StarWolves.exe` | Full DX12+DXR 1.1, 4K Borderless + Options unlock, `Layer 0x17` fix, DI8 overflow fix + smooth high-FPS cursor, HD `.dds` overrides |
| **Star Wolves 2 (2006)** | `Star Wolves 2.exe` | Full DX12+DXR 1.1, 4K Borderless + Options unlock, `Layer 0x17` fix, DI8 overflow fix + smooth high-FPS cursor, HD `.dds` overrides |
| **Star Wolves 3: Civil War (2009)** | `sw3cw.exe` | Full DX12+DXR 1.1, 4K Borderless + Options unlock, deferred SteamStub runtime hooks, DI8 overflow fix & `F11` Win32/COM input, HD `.dds` overrides |

## Installation (From GitHub Release ZIP)

1. Open your **Star Wolves** (`StarWolves.exe`), **Star Wolves 2** (`Star Wolves 2.exe`), or **Star Wolves 3: Civil War** (`sw3cw.exe`) installation directory.
2. Back up or remove any older wrapper DLLs if present (such as Steam/GOG bundled DXVK `d3d9.dll` and especially `dxgi.dll` — leaving an old `dxgi.dll` proxy in the game folder breaks DX12 initialization).
3. Extract the contents of `StarWolvesDX12_DXR_<version>.zip` directly into the game's root directory so you have:
   - `d3d9.dll`
   - `dxcompiler.dll` & `dxil.dll`
   - `sw_dx11.ini`
   - `shaders\ffp_uber.hlsl` & `shaders\post_hdr_bloom.hlsl`
   - `dx12_host64\sw_dx12_host64.exe`, `dx12_host64\dxcompiler.dll`, `dx12_host64\dxil.dll`
4. Launch the game normally (`StarWolves.exe`, `Star Wolves 2.exe`, or `sw3cw.exe` — no Windows XP compatibility mode needed) and press **F11** (+ hold **Shift**) to configure or verify `Backend: Direct3D 12 x64 Bridge (DXR 1.1)`.

## Configuration (`sw_dx11.ini`)

```ini
[General]
Backend=DX12_64
BorderlessWindowed=1
RenderWidth=0
RenderHeight=0
UIScale=0.0
OverlayScale=0.0
VSync=0
EnableHooks=1
EnableOverlay=1
LogLevel=1
ForceAnisotropy=16
MSAA=4
ShaderPath=shaders\ffp_uber.hlsl
PostShaderPath=shaders\post_hdr_bloom.hlsl

[HDR]
EnableHDRBloom=1
ToneMapMode=0
BloomIntensity=0.45
BloomThreshold=0.85
BloomKnee=0.50
AdditiveHDRBoost=2.50
Exposure=1.00

[Lighting]
PerPixelLighting=1
SpecularStrength=0.45
SpecularPower=40.0
RimStrength=0.28
RimPower=3.50
MicroBumpStrength=0.30

[RayTracing]
EnableRT=1
RTShadows=1
RTAO=1
RTReflections=1
RTDynamicLights=1
RTShadowSamples=2
RTAOSamples=2
RTShadowStrength=0.85
RTShadowSoftness=0.025
RTAOStrength=0.65
RTAORadius=15.0
RTReflectionStrength=0.55
RTDynLightStrength=1.00

[Textures]
EnableTextureOverrides=0
TextureOverrideDir=textures_hd
OverrideInterfaceTextures=1

[Input]
FixInputOverflow=1
SmoothCursor=1
```

- `Backend`: `DX12_64` (64-bit DX12+DXR bridge), `DX12` (32-bit DX12), or `DX11`.
- `RenderWidth` / `RenderHeight`: `0` uses the monitor's native resolution in Borderless mode.
- `UIScale`: `0.0` = Auto (`physH / 1080.0` when height > 1080), or set a manual multiplier (`1.0`, `1.5`, `2.0`, `2.5`, `3.0`).
- `OverlayScale`: `0.0` = Auto-scales the compact **F11** ImGui overlay to display height.
- `EnableTextureOverrides`: `0` *(default, disabled)* or `1` *(enabled)* — toggled live in **F11** (`HD Texture Overrides`).
- `TextureOverrideDir`: Relative (to the Star Wolves folder, default `textures_hd`) or absolute path to loose `.dds` overrides matching `Data\Texture\...` paths.
- `FixInputOverflow`: `1` *(default)* raises DirectInput8 buffers to `2048`, coalesces mouse axis deltas, and prevents `DI_BUFFEROVERFLOW` event drops on `1000 Hz+` mice.
- `SmoothCursor`: `1` *(default)* updates the game's cursor position every rendered frame (decoupled from the 30 Hz logic tick).

## Optional HD Texture Packs (Selective DDS Overrides)

HD texture overrides are **disabled by default** (`EnableTextureOverrides=0`), so vanilla installations without an upscaled texture pack run with zero overhead or conflicts.

### How to Install Upscaled Textures
1. Open your game root directory (where `StarWolves.exe`, `Star Wolves 2.exe`, or `sw3cw.exe` lives alongside `d3d9.dll` and `sw_dx11.ini`).
2. Create a folder named `textures_hd`:
   ```text
   <Game Root>\
     StarWolves.exe   (or "Star Wolves 2.exe" / "sw3cw.exe")
     d3d9.dll
     sw_dx11.ini
     textures_hd\
       arba_Uss.dds
       P_station.dds
       Dark Blue\...
       Interface\Carcass\128\arba_uss.dds
       Interface\splash\init00.dds
   ```
3. Copy/paste your upscaled `.dds` files directly into `textures_hd\`, keeping the same subfolder layout as inside `DATA\Data.dat` (`Data\TEXTURE\...`).
   - **Partial packs work out of the box**: you do not need every texture in the game — any texture not found inside `textures_hd\` automatically falls back to the original asset from `DATA\Data.dat`.
4. Enable HD texture overrides:
   - **In-game (recommended)**: Press **F11** (hold **Shift**), under **HD Texture Overrides** check **Enable HD Texture Overrides**, and click **Save Textures to sw_dx11.ini**. Switching ON/OFF applies **immediately on the next frame** for instant A/B comparison, and you can also toggle **Override Interface / Icon Textures** separately.
   - **Manually via INI**: Open `sw_dx11.ini` and set `EnableTextureOverrides=1` under `[Textures]`.
   - **Using an external folder**: If you prefer not to copy large texture packs into the game folder, set `TextureOverrideDir` in `sw_dx11.ini` (or **Override Folder** + **Save** in **F11**) to an absolute path such as `D:\StarWolves_HD`.

### Supported Formats
- **DX10 DDS**: `BC1`, `BC2`, `BC3` (`_UNORM` / `_SRGB`), `BC7`, `RGBA8`, `BGRA8` — including non-power-of-two upscales (e.g., `384x384`, `1536x1536`, `3072x3072`) with full mipmap chains.
- **Legacy DDS**: `DXT1`, `DXT3`, `DXT5`, and uncompressed 32-bit `BGRA8`/`RGBA8`.

## Building, Deploying & Packaging from Source

### Requirements
- Visual Studio 2022 or newer (C++ Desktop with both Win32 x86 and x64 toolsets, auto-detected via `vswhere.exe`)
- Windows SDK (`10.0`+, including `dxcompiler.dll` / `dxil.dll` for SM 6.5 DXIL + DXR)
- CMake 3.20+ and Git (`Dear ImGui v1.91.8` and `MinHook v1.3.3` are fetched automatically via `FetchContent`)

### Commands
1. Build both 32-bit `d3d9.dll` and 64-bit `sw_dx12_host64.exe`:
   ```bat
   scripts\build.bat
   ```
   Outputs: `build\d3d9.dll` and `build64\sw_dx12_host64.exe`.
2. Deploy directly to any local Star Wolves trilogy directory (auto-detects Steam/GOG install; falls back to `game_path.txt`, a path argument, or `STARWOLVES_DIR`, backing up existing `d3d9.dll`/`dxgi.dll` to `backup_dxvk\`):
   ```bat
   scripts\deploy.bat
   REM or specify path manually for SW1, SW2, or SW3:
   scripts\deploy.bat "C:\Games\Star Wolves"
   scripts\deploy.bat "C:\Games\Star Wolves 2"
   scripts\deploy.bat "C:\Games\Star Wolves 3 Civil War"
   ```
3. Build a clean GitHub Release `.zip` package into `dist\`:
   ```bat
   scripts\package_release.bat v1.1.1
   ```
   Output: `dist\StarWolvesDX12_DXR_v1.1.1.zip` (plus SHA-256 checksum).
4. Restore original backed-up DXVK files:
   ```bat
   scripts\restore_dxvk.bat
   ```
