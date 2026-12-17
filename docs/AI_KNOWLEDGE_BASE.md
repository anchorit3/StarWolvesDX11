# StarWolvesDX11 — AI Knowledge Base & Engineering History

Consolidated technical memory from renderer architecture, DXR 1.1 debugging, trilogy reverse-engineering, and input/windowed bugfix sessions.

---

## 1. Architecture Overview

### 1.1 Rendering Backends & IPC Bridge
- **Shared RHI (`src/rhi/IRenderBackend.h`)**:
  - `DX12_64` *(default)*: `DX12BridgeBackend` (32-bit proxy side) serializes commands into a 64 MB shared-memory ring (`BridgeProtocol.h`: `kBridgeMagic = 'SW64'`, `kBridgeVersion = 2`, `kBridgeShmSize = 64 MB`, `kBridgeHeaderSize = 4096`) consumed by `sw_dx12_host64.exe` (`HostMain.cpp`), which drives `DX12Backend`.
  - `DX12`: In-process 32-bit fallback (no hardware DXR because 32-bit drivers report `RaytracingTier = 0`).
  - `DX11`: In-process DX11 fallback (`DX11Backend`).
- **Shaders (`shaders/`)**:
  - `ffp_uber.hlsl` (SM 6.5 DXIL via `dxcompiler.dll`, SM 5.0 fallback): Fixed-function emulation + Blinn-Phong lighting (up to 8 D3D9 lights), Fresnel rim lighting, procedural screen-space micro-bump, and inline `RayQuery` DXR 1.1 (RT shadows with IGN dithering, cosine-weighted RTAO, RT hull reflections, clustered RT dynamic point lights).
  - `post_hdr_bloom.hlsl`: RGBA16F HDR scene target -> 5-level `R11G11B10F` Karis-filtered Bloom -> ACES Filmic / Reinhard / Neutral tone mapping + MSAA (`1x`/`2x`/`4x`/`8x`).
- **Selective Texture Overrides (`src/d3d9/TextureOverride.cpp`)**:
  - Intercepts `LoadTexture` / `LoadTextureEx` to look up matching loose `.dds` files in `TextureOverrideDir` (default `textures_hd\`) supporting DX10 (`BC1`/`BC2`/`BC3`/`BC7`, `_SRGB`, NPOT) and legacy formats, with live `F11` toggle (`EnableTextureOverrides`).

---

## 2. Verified Trilogy Reverse Engineering (`src/hooks/EngineHooks.cpp`)

### 2.1 Star Wolves 1 (`StarWolves.exe`, `TS=0x430EFB16`, `Size=0x00312000`)
- `LoadTexture`: `0x0045EFA0`, `LoadTextureEx`: `0x0045F100`
- `RenderAllLayers`: `0x00427550` (prologue hookable directly)
- `Layer17Ctor`: `0x00428290` (initializes uninitialized `+0x1C` `m_bUpdate = 1` fixing frozen projectiles)
- `SetDeviceCoopLevel`: `0x00423260`, `InputPoll`: `0x00423EF0`
- `ChangeResolution`: `0x00406AD0`, `OptionsWindowInit`: `0x00507960`, `GuiFindControl`: `0x004669A0`
- `g_Root`: `0x006DA200` (`Engine3D` `+0x78`, `OptFullscreen` `+0x88`, `Checked` `+0x204`)
- Options resolution filter patch: `0x00508417` (5 bytes, bypasses hard 4:3 / low-res cap)

### 2.2 Star Wolves 2 (`Star Wolves 2.exe`, `TS=0x464AACAD`, `Size=0x003EE000`)
- `LoadTexture`: `0x00465BB0`, `LoadTextureEx`: `0x00465D20`
- `RenderAllLayers`: `0x0042A7D0` (**hooked via call site `0x00406ADF`** because function prologue is only 4 bytes before a loop target!)
- `Layer17Ctor`: `0x0042B610`
- `SetDeviceCoopLevel`: `0x00425ED0`, `InputPoll`: `0x00426BB0`
- `ChangeResolution`: `0x004073E0`, `OptionsWindowInit`: `0x0055EC00`, `GuiFindControl`: `0x0046DED0`
- `g_Root`: `0x007B0B38` (`Engine3D` `+0x94`, `OptFullscreen` `+0x90`, `Checked` `+0x228`)
- Options resolution filter patch: `0x0055F7E3` (6 bytes)

### 2.3 Star Wolves 3: Civil War (`sw3cw.exe`, `TS=0x4B9BC98D`, `Size=0x0046A000`)
- Protected by SteamStub: `.text` is encrypted/packed at `DllMain` time.
- **Deferred Hook Scan**: Triggered inside `Direct3DCreate9` (`PerformDeferredSw3Scan()`), locating `LoadTexture`, `LoadTextureEx`, `RenderAllLayers` call site, `SetCoopLevel`, `InputPoll`, `ChangeResolution`, `OptionsWindowInit`, `GuiFindControl`, `g_Root`, and Options resolution filter by byte-pattern/string anchors.
- **Never** patch `Layer 0x17` in SW3 (already fixed upstream by the game).

---

## 3. Hard-Won Pitfalls & Solved Bugs

1. **x87 FPU Precision Crash (`1.#QNAN0` in ODE Physics)**:
   - Creating a D3D device/swapchain alters x87 CW from `_PC_53` (double precision) to 24-bit single precision unless guarded. Every boundary in `ProxyD3D9` / `ProxyDevice9` captures `origFpuCw = _control87(0, 0)` and restores `_control87(m_origFpuCw, _MCW_PC | _MCW_RC | _MCW_EM)`.
2. **64-bit Out-of-Process Host for DXR 1.1**:
   - 32-bit WOW64 GPU drivers disable DXR (`RaytracingTier = 0`); moving the DX12 device & DXR execution into 64-bit `sw_dx12_host64.exe` unlocks full Tier 1.1 `RayQuery`.
3. **`nvwgf2um` Crash & Upload Ring Exhaustion During Mid-Frame Flushes (`fcb3133`, `82ccae1`)**:
   - Large dynamic VB/IB streams previously exhausted the upload ring mid-draw causing `nvwgf2um` driver crashes or dropping RT state on flush. Fixed by expanding upload ring to 64 MB, slicing large `DrawIndexed` calls, keeping RT active across flushes, and auto-promoting mid-frame updated buffers to preserve TLAS stability.
4. **Pre-`BeginScene` `Clear` Drop in Deferred DX12 Queue (`6d43fed`)**:
   - Fixed deferred DX12 queue dropping `Clear` calls issued prior to `BeginScene`, and allowed non-additive BLAS casters cleanly.
5. **Tactical 3D Rings Polluting Bloom & RT Lights (`1d9a537`)**:
   - Excluded `ship_selection.dds`, selection rings, waypoints, and UI overlays from RT dynamic light extraction and `AdditiveHDRBoost`.
6. **`1000 Hz+` Mouse Lag & `DI_BUFFEROVERFLOW` (`ea51f92`)**:
   - High-polling-rate mice overflowed the game's 16/64-slot DirectInput8 buffer (`DI_BUFFEROVERFLOW = 0x1`). Fixed universally across SW1/SW2/SW3 by raising `DIPROP_BUFFERSIZE` to `2048`, coalescing consecutive mouse axis deltas (preserving button/key edges), returning `S_OK`, and decoupling visual cursor smoothing from the 30 Hz logic tick (`SmoothCursor=1`).
7. **Windowed Mode Resize Snapping & Unfocused/Titlebar Clicks (`8ac783f`)**:
   - Resizing while already in windowed mode (`wasWindowed && windowed`) now passes `preservePos=true` (`SWP_NOMOVE`) across DX11, DX12, and DX12Bridge backends.
   - `Hook_DIDev_SetCooperativeLevel` and `Hook_SetDeviceCoopLevel` enforce `DISCL_NONEXCLUSIVE` in both Borderless and Windowed modes, and `Hook_InputPoll` swallows DirectInput clicks outside the client area or while unfocused in Windowed mode (`s_btnStartedInClient` preserves drag-outs).

---

## 4. Release History

- **v1.0.0** (`2acac7a`..`2405e3b`): Initial DX11 proxy -> Phase 3A DX12 -> 64-bit DX12/DXR Tier 1.1 bridge (`sw_dx12_host64.exe`), RGBA16F HDR + Karis Bloom + MSAA + Blinn-Phong/Rim/MicroBump + RT Shadows/RTAO/Reflections/Dynamic Lights.
- **v1.0.1** (`38f992d`): Optional selective HD `.dds` texture overrides with live `F11` toggle (`TextureOverride`).
- **v1.1.0** (`4195b8d`): Added **Star Wolves 2** (`Star Wolves 2.exe`) and **Star Wolves 3: Civil War** (`sw3cw.exe` SteamStub deferred scan) support + universal COM DirectInput8 & `F11` overlay fixes.
- **v1.1.1** (`ea51f92`): Added `1000 Hz+` DirectInput8 buffer overflow fix, per-frame smooth cursor decoupling, and compact collapsible `F11` ImGui UI.
- **v1.1.2** (`8ac783f`): Windowed-mode resize position preservation (`SWP_NOMOVE`), `DISCL_NONEXCLUSIVE` in Windowed mode, and swallowing DirectInput8 clicks outside client rect / unfocused window.
- **v1.1.3** (`96ac0c8`..`55c6415`): Bundled `sw_dx12_version.txt` in release packages for companion `SW-MP` launcher version checks.
- **v1.1.4**: Fixed **Star Wolves 3: Civil War** Options crash (`sw3cw.exe+0x0008427B`) by adding explicit `OptionsWindow` field offsets in `GameProfile` and disabling the unverified `OptionsWindowInit` hook in SW3; also fixed shutdown use-after-free crashes in `ProxyVertexBuffer9`, `ProxyIndexBuffer9`, and `ProxyTexture9` (`d3d9.dll+0x000346CE`/`0x000347AE`) using a shared `ProxyDevice9` liveness flag (`m_alive`).
