# Changelog

All notable enhancements built on top of [`carot1209/ror2-ios`](https://github.com/carot1209/ror2-ios).

## v1.13 — Spatial 3D Audio & Contextual Mobile HUD
- **3D Spatial Audio Fix (`wwise_runtime/`)**:
  - Implemented `CSharp_SetDefaultListeners`, `CSharp_SetListeners`, and `CSharp_RegisterSpatialAudioListener` in `r2_wwise_api.c` (123 native bindings).
  - Fixed parent `ActorMixer` 3D positioning inheritance in `r2_bnk.c` and `r2_mixer.c` so world/enemy sounds attenuate properly instead of playing at 100% 2D volume across the map.
  - Tightened distance rolloff (`0–5m` full, smooth inverse-square falloff, hard cull at `75m`).
- **Contextual `USE` & `EQ` Buttons (`TouchControls.cs`, `TouchIcons.cs`)**:
  - Replaced `USE` icon with a yellow hand-touching-circle SDF sprite that appears only when an interactable prompt is shown.
  - `EQ` button now appears only when an equipment is held (both remain visible in Edit Layout mode).

## v1.12 — Live HUD Skill Icons & Sprite Touch Controls
- Added `TouchIcons.cs` procedural anti-aliased SDF icon generator.
- Upgraded `M1`, `M2`, `SHIFT`, `ULT`, and `EQ` buttons to display live RoR2 HUD skill/equipment icons with vertical cooldown sweeps, countdown seconds, and stock/charge badges (zero-GC `SmallInts` cache).
- Wired RoR2's built-in `texSprintIcon` (tinted green) and `texInventoryIcon` into `RUN` and `ITEMS`.

## v1.11 — DLC1 + DLC2 Support & Thermal Optimization
- **DLC Support (`DlcEntitlements.cs`, `Boot.cs`, `ContentFilter.cs`)**:
  - Enabled DLC1 (*Survivors of the Void*) and DLC2 (*Seekers of the Storm*) with dynamic bundle detection and `IUserEntitementsResolverNetworkAndLocal`.
- **Thermal & Battery Optimization (`ThermalOpt.cs`, `DefaultSettings.cs`, `r2_mixer.c`, `r2_audio_ios.m`, `HealthBarFix.cs`, `TouchControls.cs`)**:
  - Native aspect-preserving Metal scaling (`0.78×` → `1994×920` on iPhone 15 Pro, -66.5% GPU fill-rate).
  - Disabled heavy desktop post-processing (`HopooSSR`, AO, MotionBlur, DoF, soft particles, screen distortion) while preserving `RampFog` and `ColorGrading`.
  - Added 30 FPS pause-menu thermal cooldown.
  - Optimized ARM64 Wwise mixer (1:1 44.1 kHz block-mix fast path, 3D pre-cull, 28-voice cap, `23.2 ms` IO buffer → -65.9% RT CPU).
  - Eliminated per-frame C# GC allocations in `HealthBarFix` and `TouchControls` (`0.0 KB/s`).

## v1.10 — Apple Metal TBDR Depth & Shader Fixes
- Patched `Unity.Postprocessing.Runtime.dll` (`RuntimeUtilities.SetRenderTargetWithLoadStoreAction` & `BuiltinBlit`) to use `RenderBufferLoadAction.Load`, fixing Apple Metal TBDR depth buffer corruption.
- Patched `RoR2.PostProcess.SobelCommandBuffer.Rebuild()` (`ResolvedDepth` → `None`).
- Promoted all 1,067 `_CameraDepthTexture` samples in `ShaderGraft/Msl.cs` from `half4` to full 32-bit `float4`.
- Fixed `CalmWater [DX11] [Double Sided]` fallback in `ShaderGraft/Program.cs` (fixed dark swamp water on Stage 2).

## v1.7 – v1.9 — Native ARM64 Wwise Audio, HealthBarFix, Layout Editor & Fast Builds
- Built full native ARM64 Wwise runtime + Vorbis WEM decoder (`wwise_runtime/`), replacing silent stubs.
- Added native `HealthBarFix.cs` (fixing black enemy health bars on Apple Silicon without BepInEx).
- Built `TouchInputCore.cs` + `TouchLayoutStore.cs` + Pause-menu drag-and-drop Layout Editor; fixed M2 combat lockup and added >50% stick auto-sprint.
- Added incremental Unity `Append` + `OptimizeSize` + no-dSYM `xcodebuild` pipeline (~110s rebuilds).

## v1.0 – v1.6 — Initial Playable iOS Port & Singleplayer Fix
- Fixed offline singleplayer launch (`NetworkManagerSystemIOS.cs`, Steamworks bypass, `RunReport` path).
- Added initial `TouchControls.cs` virtual stick + combat buttons with non-passthrough left stick.
