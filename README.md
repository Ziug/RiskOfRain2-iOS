# Risk of Rain 2 for iOS

Convert a legally owned PC copy of Risk of Rain 2 into a native iOS (ARM64 / Metal) `.ipa`. Built on top of [carot1209/ror2-ios](https://github.com/carot1209/ror2-ios), which created the original PC-to-iOS AssetBundle converter, DXBC-to-Metal `ShaderGraft`, and `GameShell` pipeline.

This repository only contains build tools, scripts, and runtime shims. It does not distribute any Risk of Rain 2 game files, DLLs, shaders, textures, audio banks, or `.ipa` files. You need your own PC installation of the game.

<p align="center">
  <img src="docs/media/gameplay.gif" alt="Risk of Rain 2 running natively on iPhone 15 Pro" width="760"/>
</p>

*60 FPS gameplay on an iPhone 15 Pro (Apple Metal) with native ARM64 audio, live HUD skill icons, and working enemy health bars.*

## Screenshots

| Combat and HUD | Character select (both expansions) | Touch layout editor |
|:---:|:---:|:---:|
| <img src="docs/media/gameplay.jpg" alt="Gameplay with Beetle Queen boss and live HUD touch controls" width="280"/> | <img src="docs/media/character_select.jpg" alt="Character select showing Survivors of the Void and Seekers of the Storm enabled" width="280"/> | <img src="docs/media/layout_editor.jpg" alt="In-game touch layout editor with Save, Reset, and Cancel" width="280"/> |

<details>
<summary>Seekers of the Storm: Gilded Blessing on iOS</summary>
<br/>
<p align="center">
  <img src="docs/media/dlc_sots.gif" alt="Receiving Gilded Blessing from Seekers of the Storm on iOS" width="680"/>
</p>
</details>

## What changed from carot1209/ror2-ios

| Area | Upstream `carot1209/ror2-ios` | This fork |
|---|---|---|
| Audio | Stubbed (silent) | Native ARM64 Wwise runtime (`r2_bnk`, `r2_mixer`, `r2_audio_ios`, Vorbis WEM decoder) with music crossfading, 3D stereo panning, parent ActorMixer 3D inheritance, and 75m distance culling |
| Touch controls and HUD | None | Virtual joystick (isolated from camera aim, auto-sprints past 50% forward deflection), live skill and equipment icons with cooldown sweeps, countdown timers, and stock badges, contextual interact and equipment buttons, sprint indicator, and a drag-and-drop layout editor in the pause menu |
| Singleplayer and networking | Blocked at startup by EOS/Steam | Offline singleplayer works (`NetworkManagerSystemIOS.cs`, Steamworks stub fix, `RunReport` saved to `persistentDataPath`) |
| Expansions | Blocked by `ContentFilter` | Dynamic bundle detection and `DlcEntitlementsIOS` resolver for both *Survivors of the Void* and *Seekers of the Storm* |
| Metal VFX and depth | Broken depth, outlines, and water | Metal TBDR depth-preserve fix (`RenderBufferLoadAction.Load`), FP32 `_CameraDepthTexture` promotion (1,067 samples), `SobelCommandBuffer` fix, and `CalmWater` fallback fix (fixes Stage 3 sun bleed, warbanner/teleporter speckles, dark swamp water, and see-through outlines) |
| Enemy health bars | Black rectangles on Apple Silicon | Native `HealthBarFix.cs` (no BepInEx needed) with 0 B/s GC |
| Thermal and battery | Native 460 PPI, runs hot at 60 FPS | -66.5% GPU fill-rate, -66.6% GPU memory bandwidth, -65.9% Wwise RT CPU, -50% CoreAudio wakeups, 0 KB/s UI/healthbar GC, and a 30 FPS cap in the pause menu |
| Rebuild speed | Full rebuild every run | ~110-second incremental rebuilds (`Append`, `OptimizeSize`, no dSYM, checksum `rsync`) |
| Build workflow | Manual multi-step commands | Single `./build_ror2_ios.sh` script with `--verify-only` and bundle caching |

## Building

### Requirements

The entire conversion and `.ipa` build were developed and run on an **M1 MacBook Air with 8 GB RAM**, so a high-spec Mac is not required. The first full AssetBundle conversion takes a while, while incremental rebuilds afterwards take around 110 seconds.

You will need:
- macOS with Xcode installed (Apple Silicon recommended)
- Unity `2021.3.33f1` with the iOS Build Support module
- .NET SDK (`dotnet` 8 or 10; `DOTNET_ROLL_FORWARD=Major` is set by the script)
- Python 3
- Native helper binaries placed in `./native_bins/` (or passed via `--native-dir`):
  - `hlslcc_cli` (built from `tools/hlslcc_cli` and [Unity-Technologies/HLSLcc](https://github.com/Unity-Technologies/HLSLcc))
  - `libastcenc.dylib` (from Unity's bundled `astcenc` or [ARM astc-encoder](https://github.com/ARM-software/astc-encoder))
  - `libTexture2DDecoderNative.dylib` (from [AssetStudio](https://github.com/Perfare/AssetStudio))
- A legally owned PC copy of Risk of Rain 2 (Steam, CrossOver, Wine, or Windows install)

### Clone and build

```bash
git clone https://github.com/Ziug/RiskOfRain2-iOS.git
cd RiskOfRain2-iOS
chmod +x build_ror2_ios.sh
./build_ror2_ios.sh \
  --game "/path/to/Risk of Rain 2" \
  --unity "/Applications/Unity/Hub/Editor/2021.3.33f1/Unity.app" \
  --native-dir "./native_bins"
```

To check that the toolchain, managed DLL patcher, `GameShell` generator, and ARM64 Wwise audio runtime compile without invoking Unity or Xcode, run:

```bash
./build_ror2_ios.sh --game "/path/to/Risk of Rain 2" --verify-only
```

This verification pass takes about 10 seconds.

### Sideloading and device notes

The finished package is written to `build_out/RiskOfRain2_iOS_full.ipa` (~2.2 GB). Install it with LiveContainer, TrollStore, SideStore, or AltStore.

Tested primarily on an iPhone 15 Pro (A17 Pro) running through LiveContainer. A device with at least 6 GB of RAM is recommended; lower-RAM devices may get jetsam-killed by iOS during stage loads.

## Benchmarks

Measured with the included benchmark suite on an iPhone 15 Pro (Apple Silicon ARM64) against the unoptimized `v1.10` port:

| Metric | Baseline | Optimized | Change |
|---|---:|---:|---:|
| Render resolution (iPhone 15 Pro) | `2556×1179` (`3.01 MP`, 460 PPI) | `1994×920` (`1.83 MP`, 359 PPI) | -39.1% pixels |
| Full-screen equivalent passes / frame | `4.55×` | `2.50×` | -45.1% passes |
| Shaded fill-rate @ 60 FPS | `822.7 MP/s` | `275.2 MP/s` | -66.5% |
| Est. GPU memory bandwidth @ 60 FPS | `11.52 GB/s` | `3.85 GB/s` | -66.6% |
| Pause-menu frame cap | None (60 FPS) | 30 FPS | -50% pause load |
| Wwise mixer (32 near + 16 far SFX) | `589.1 µs` @ 512f (`5.07%` RT CPU, `5.55 MB`) | `401.8 µs` @ 1024f (`1.73%` RT CPU, `4.14 MB`) | -65.9% CPU, -25.4% RAM |
| CoreAudio RT wakeups | `86.2 /s` (`11.6 ms`) | `43.1 /s` (`23.2 ms`) | -50.0% wakeups |
| `TouchControls` + `HealthBarFix` GC | `44.4 KB/s` | `0.0 KB/s` | -100% GC |

## Touch controls

- Left virtual stick handles movement and is isolated from camera aiming so dragging it never jerks the crosshair. Pushing past 50% forward triggers auto-sprint.
- Dragging on the right side of the screen aims the camera.
- Skill buttons (`M1`, `M2`, `SHIFT`, `ULT`) pull the active survivor's real HUD icons, including dynamic overrides for Void Fiend, Captain, Mul-T, Railgunner, and Heretic, with vertical cooldown fills, countdown numbers, and stock badges.
- The yellow interact (`USE`) button only appears when an interactable prompt is in range.
- The equipment (`EQ`) button shows your current equipment icon and cooldown, and stays hidden when your slot is empty.
- The `RUN` button tints green while sprinting.
- Open the pause menu and tap `MENU -> EDIT LAYOUT` to drag any control inside the safe area, then save, reset, or cancel.

## Project layout

```text
├── build_ror2_ios.sh              # Automated PC -> iOS .ipa builder
├── scripts/
│   └── convert_bundles.py         # Parallel AssetBundle + Metal Shader + ASTC converter
├── native/ios_plugins/            # RoR2IOSPlugins.m (logging/RAM) and RoR2Swap.m
└── tools/
    ├── R2Patcher/                 # Mono.Cecil IL patcher (Metal TBDR, Wwise, Rewired, Steam)
    ├── ShaderGraft/               # DXBC -> Metal MSL graft + FP32 depth + CalmWater fixes
    ├── BundleConv/ & BundlePack/  # Platform target & LZ4 bundle re-packing
    ├── DataConv/                  # globalgamemanagers / sharedassets ASTC & Metal conversion
    └── GameShell/
        ├── tao_project.py         # Generates Unity 2021.3 iOS shell project
        ├── ghep_ban.py            # Merges Unity Xcode output with converted game data
        ├── ghep_ipa.py            # Packages 1,268 bundles + 263 Wwise audio banks into .ipa
        ├── Editor/ShellBuild.cs   # Incremental Append + OptimizeSize Unity iOS builder
        ├── wwise_runtime/         # Native ARM64 Wwise engine (r2_bnk, r2_mixer, r2_audio_ios, vorbis)
        └── RoR2iOS/               # Boot, DlcEntitlements, ThermalOpt, HealthBarFix,
                                   # TouchControls, TouchIcons, TouchInputCore, TouchLayoutStore,
                                   # NetworkManagerSystemIOS, ContentFilter, DefaultSettings
```

## Credits

- [carot1209/ror2-ios](https://github.com/carot1209/ror2-ios) for the original RoR2 iOS conversion toolkit (`BundleConv`, `ShaderGraft`, `DataConv`, `R2Patcher`, `GameShell`, `RoR2Swap.m`).
- [Unity-Technologies/HLSLcc](https://github.com/Unity-Technologies/HLSLcc) for the DXBC-to-Metal Shading Language transpiler.
- [LevTeam/MacosHealthbarsFix](https://thunderstore.io/package/LevTeam/MacosHealthbarsFix/) for the reference behind the Apple Silicon / Metal enemy health bar fix.
- Hopoo Games and Gearbox for making *Risk of Rain 2*. Please support the developers and only convert your own legally owned copy.
