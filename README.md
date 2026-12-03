# StarWolvesDX11

32-bit (`Win32`/`x86`) hybrid DirectX 9 to DirectX 11 proxy renderer (`d3d9.dll`) for **Star Wolves (2004)**, built on top of a thin RHI (`IRenderBackend`) designed for future DirectX 12 + DXR ray tracing support.

## Features

- **Faithful Direct3D 11 Fixed-Function Replacement** ([shaders/ffp_uber.hlsl](shaders/ffp_uber.hlsl)):
  - Full 3D & `XYZRHW` screen-space rendering, up to 8 lights, 2 texture stages (including `MODULATEALPHA_ADDCOLOR`, `MODULATECOLOR_ADDALPHA`, `BLENDFACTORALPHA`, `BLENDTEXTUREALPHAPM`), texgen (`CAMERASPACEREFLECTIONVECTOR`, `SPHEREMAP`), alpha testing, and fog.
  - Preserves the game's original x87 FPU control word (`_PC_53`) across DX11 init, device creation, reset, and present so 64-bit ODE physics does not break with `1.#QNAN0`.
- **HDR Rendering, Mip-Chain Bloom & Tone Mapping** ([shaders/post_hdr_bloom.hlsl](shaders/post_hdr_bloom.hlsl)):
  - Offscreen `RGBA16F` scene buffer + 5-level `R11G11B10F` Karis-filtered Bloom chain.
  - Smart additive HDR boost (`AdditiveHDRBoost`) so lasers, engine thrusters, explosions, and flares glow naturally in HDR.
  - Selectable ACES Filmic, Reinhard Luminance, or Neutral tone mapping with live sliders & INI persistence under **F11**.
- **Native 4K Borderless Fullscreen & Independent UI Scaling**:
  - `Per-Monitor DPI Aware v2` + DXGI Flip Model (`DXGI_SWAP_EFFECT_FLIP_DISCARD`, tearing support).
  - Decouples physical 3D rendering resolution (`3840x2160` on 4K displays, or custom `RenderWidth`/`RenderHeight`) from the virtual UI/mouse coordinate space (`UIScale=0.0` auto-calculates `physH / 1080.0`, i.e., `2.0x` -> `1920x1080` virtual at 4K).
  - Scales `D3D11_VIEWPORT` and scissor rects cleanly so 3D scenes, hangar 3D ship previews, 3D-to-2D tactical ship brackets, menus, fonts, and DirectInput8 cursor clamping remain aligned.
  - Unlocks all 32-bit monitor resolutions (`>= 1024x720`) directly in the game's native **Options** menu (`0x00508417`) and syncs changes (`0x00406AD0`) with `sw_dx11.ini`.
  - Converts `DISCL_EXCLUSIVE` to `DISCL_NONEXCLUSIVE` in Borderless mode (`0x00423260`) for smooth Alt+Tab.
- **Built-in Engine Bugfix (`Layer 0x17`)**:
  - Hooks `StarWolves.exe` Layer `0x17` constructor (`0x00428290`) to initialize the uninitialized `m_bUpdate` flag (`+0x1C`), permanently fixing the classic Windows 10/11 bug where lasers/projectiles freeze mid-air and enemies become invulnerable without requiring Windows XP/98 compatibility mode.
- **Dear ImGui Debug Overlay (`F11`)**:
  - Press **F11** to toggle pass stats, FPS, render toggles (wireframe, VSync, lighting, fog, alpha test, anisotropy), UI scale presets, texture VFS inspector, and recent logs.
  - Hold **Shift** while the overlay is open to interact with ImGui via the DirectInput8 `Input::Poll` hook (`0x00423EF0`); click-through when Shift is not held.

## Configuration (`sw_dx11.ini`)

```ini
[General]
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
ShaderPath=shaders\ffp_uber.hlsl
```

- `RenderWidth` / `RenderHeight`: `0` uses the monitor's native resolution in Borderless mode.
- `UIScale`: `0.0` = Auto (`physH / 1080.0` when height > 1080), or set a manual multiplier (`1.0`, `1.5`, `2.0`, `2.5`, `3.0`).
- `OverlayScale`: `0.0` = Auto-scales the **F11** ImGui overlay to display height.

## Building & Deploying

### Requirements
- Visual Studio 2022 or newer (C++ Desktop / Win32 x86 toolset, auto-detected via `vswhere.exe`)
- Windows SDK (`10.0`+)
- CMake 3.20+ and Git (dependencies `Dear ImGui v1.91.8` and `MinHook v1.3.3` are fetched automatically via `FetchContent`)

### Commands
1. Build 32-bit `d3d9.dll`:
   ```bat
   scripts\build.bat
   ```
   Output: `build\d3d9.dll`
2. Deploy to Star Wolves directory (auto-detects Steam/GOG install; if not found, creates `game_path.txt` where you can paste your path — or copy `game_path.example.txt` to `game_path.txt`, pass a path argument, or set `STARWOLVES_DIR`. Backs up any existing `d3d9.dll`/`dxgi.dll` to `backup_dxvk\`):
   ```bat
   scripts\deploy.bat
   REM or specify path manually:
   scripts\deploy.bat "C:\Games\Star Wolves"
   ```
3. Restore original backed-up DXVK files:
   ```bat
   scripts\restore_dxvk.bat
   ```
