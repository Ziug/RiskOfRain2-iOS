<div align="center">

# 🌧️ Risk of Rain 2 for iOS — Enhanced Port Toolkit

**Play your legally owned PC copy of Risk of Rain 2 natively on iPhone & iPad (Apple Silicon / Metal) with full audio, live HUD touch controls, DLC1 + DLC2 support, and 60 FPS thermal optimization.**

[![Platform](https://img.shields.io/badge/Platform-iOS%2015%2B%20(arm64)-0A84FF?style=for-the-badge&logo=apple&logoColor=white)](https://developer.apple.com/metal/)
[![Graphics](https://img.shields.io/badge/Graphics-Apple%20Metal-FF6B35?style=for-the-badge)](#metal-shader--visual-fixes)
[![Audio](https://img.shields.io/badge/Audio-Native%20ARM64%20Wwise-2EA043?style=for-the-badge)](#native-arm64-wwise-audio-engine)
[![DLC](https://img.shields.io/badge/DLC-SotV%20%2B%20SotS-8957E5?style=for-the-badge)](#dlc1--dlc2-support)
[![Unity](https://img.shields.io/badge/Unity-2021.3.33f1-222222?style=for-the-badge&logo=unity&logoColor=white)](https://unity.com/)

> **Foundation & Credit**: Built on top of **[carot1209/ror2-ios](https://github.com/carot1209/ror2-ios)** — thank you to `@carot1209` for creating the original PC→iOS AssetBundle, DXBC→Metal `ShaderGraft`, and `GameShell` foundation!

<br/>

<img src="docs/media/gameplay.gif" alt="Risk of Rain 2 running natively on iPhone 15 Pro" width="760"/>

*Live 60 FPS gameplay on iPhone 15 Pro (Apple Metal) — native ARM64 audio, live HUD skill icons, and enemy health bars.*

</div>

---

## 📸 Showcase & Screenshots

| Live Combat & HUD | DLC1 + DLC2 Character Select | Pause → Drag-and-Drop Layout Editor |
|:---:|:---:|:---:|
| <img src="docs/media/gameplay.jpg" alt="Gameplay with Beetle Queen boss and live HUD touch controls" width="280"/> | <img src="docs/media/character_select.jpg" alt="Character select showing Survivors of the Void and Seekers of the Storm DLCs enabled" width="280"/> | <img src="docs/media/layout_editor.jpg" alt="In-game touch layout editor with Save, Reset, and Cancel" width="280"/> |

<details>
<summary><b>🎬 Watch Seekers of the Storm (DLC2) — Gilded Blessing in action on iOS</b></summary>
<br/>
<div align="center">
  <img src="docs/media/dlc_sots.gif" alt="Receiving Gilded Blessing from Seekers of the Storm DLC on iOS" width="680"/>
</div>
</details>

---

> [!IMPORTANT]
> **Legal & Copyright Notice**: This repository contains **only original build tools, scripts, and runtime shims**. It does **not** include or distribute any Risk of Rain 2 game files, DLLs, shaders, textures, audio banks, or `.ipa` files. You must supply your own legally purchased PC copy of Risk of Rain 2.

---

## ✨ What's New vs. Upstream [`carot1209/ror2-ios`](https://github.com/carot1209/ror2-ios)

| Feature | Upstream `ror2-ios` | **This Enhanced Edition** |
|---|:---:|:---|
| **Audio (Music + 3D SFX)** | Stubbed (silent) | **Full native ARM64 Wwise runtime** (`r2_bnk`, `r2_mixer`, `r2_audio_ios`, Vorbis WEM decoder) with music crossfading, 3D stereo panning, parent ActorMixer 3D inheritance, and 75m distance culling |
| **Touch Controls & HUD** | None | **Full mobile HUD**: virtual joystick (non-passthrough, auto-sprint >50% deflection), **live HUD skill & equipment icons with vertical cooldown sweeps + countdown + stock badges**, contextual **yellow interact button** & **equipment button**, green sprint icon, and an **in-game Pause → Edit Layout** drag-and-drop editor with Save/Reset |
| **Singleplayer & Networking** | EOS/Steam startup block | **Offline singleplayer ready** (`NetworkManagerSystemIOS.cs`, Steamworks stub fix, `RunReport` persistentDataPath) |
| **DLC Support** | Blocked by `ContentFilter` | **Full DLC1 (*Survivors of the Void*) & DLC2 (*Seekers of the Storm*)** dynamic bundle detection + `DlcEntitlementsIOS` resolver |
| **Apple Metal VFX & Depth** | Broken depth/outline/water | **Metal TBDR depth-preserve fix** (`RenderBufferLoadAction.Load`), **FP32 `_CameraDepthTexture` promotion** (1,067 samples), `SobelCommandBuffer` fix, and `CalmWater` fallback fix (fixes Stage 3 sun through walls, warbanner/teleporter speckles, dark swamp water, see-through outlines) |
| **Enemy Health Bars** | Black rectangles on Apple Silicon | **Native `HealthBarFix.cs`** (no BepInEx required) — fixes black enemy health bars with 0 B/s GC |
| **Thermal & Battery Opt** | Native 460 PPI, hot at 60 FPS | **-66.5% GPU fill-rate**, **-66.6% GPU bandwidth**, **-65.9% Wwise RT CPU**, **-50% CoreAudio wakeups**, **-100% UI/healthbar GC**, **30 FPS pause-menu cooldown** |
| **Rebuild Speed** | Full rebuild every time | **~110-second incremental builds** (`Append` + `OptimizeSize` + no dSYM + checksum `rsync`) |
| **Automation** | Manual multi-step commands | **One-command `./build_ror2_ios.sh`** with `--verify-only` & bundle caching |

---

## 📊 Thermal & Performance Benchmark (iPhone 15 Pro / Apple Silicon ARM64)

Measured with the included benchmark suite against the unoptimized `v1.10` port:

| Metric | Baseline | **Optimized** | Improvement |
|---|---:|---:|---:|
| Render Resolution (iPhone 15 Pro) | `2556×1179` (`3.01 MP`, 460 PPI) | **`1994×920`** (`1.83 MP`, 359 PPI) | **-39.1% pixels** |
| Full-Screen Equiv Passes / Frame | `4.55×` | **`2.50×`** | **-45.1% passes** |
| Shaded Fill-Rate @ 60 FPS | `822.7 MP/s` | **`275.2 MP/s`** | **-66.5%** |
| Est. GPU Memory Bandwidth @ 60 FPS | `11.52 GB/s` | **`3.85 GB/s`** | **-66.6%** |
| Pause-Menu Thermal Cooldown | None (60 FPS) | **30 FPS** | **-50% pause load** |
| Wwise Mixer (32 Near + 16 Far SFX) | `589.1 µs` @ 512f (`5.07%` RT CPU, `5.55 MB`) | **`401.8 µs` @ 1024f (`1.73%` RT CPU, `4.14 MB`)** | **-65.9% CPU, -25.4% RAM** |
| CoreAudio RT Wakeups | `86.2 /s` (`11.6 ms`) | **`43.1 /s` (`23.2 ms`)** | **-50.0% wakeups** |
| `TouchControls` + `HealthBarFix` GC | `44.4 KB/s` | **`0.0 KB/s`** | **-100% GC** |

---

## 🚀 Quick Start (macOS Apple Silicon)

### Prerequisites
- **macOS** (Apple Silicon recommended) with **Xcode** installed
- **Unity `2021.3.33f1`** with the **iOS Build Support** module
- **.NET SDK** (`dotnet` 8 or 10; `DOTNET_ROLL_FORWARD=Major` is set automatically)
- **Python 3**
- Native helper binaries in `./native_bins/` (or pass `--native-dir`):
  - `hlslcc_cli` (built from `tools/hlslcc_cli` + [Unity-Technologies/HLSLcc](https://github.com/Unity-Technologies/HLSLcc))
  - `libastcenc.dylib` (from Unity's bundled `astcenc` or [ARM astc-encoder](https://github.com/ARM-software/astc-encoder))
  - `libTexture2DDecoderNative.dylib` (from [AssetStudio](https://github.com/Perfare/AssetStudio))
- Your legally owned PC installation of **Risk of Rain 2** (Steam / CrossOver / Wine / Windows copy)

### 1. Clone the repository
```bash
git clone https://github.com/Ziug/RiskOfRain2-iOS.git
cd RiskOfRain2-iOS
```

### 2. Build the `.ipa` (one command)
```bash
chmod +x build_ror2_ios.sh
./build_ror2_ios.sh \
  --game "/path/to/Risk of Rain 2" \
  --unity "/Applications/Unity/Hub/Editor/2021.3.33f1/Unity.app" \
  --native-dir "./native_bins"
```

> **Tip — Fast Verification Without Unity/Xcode**:
> Run `./build_ror2_ios.sh --game "/path/to/Risk of Rain 2" --verify-only` to build all 5 `.NET` tools, patch the managed DLLs, generate `GameShell`, and cross-compile the native ARM64 Wwise audio runtime in ~10 seconds.

### 3. Sideload onto your iPhone / iPad
The finished `.ipa` is written to `build_out/RiskOfRain2_iOS_full.ipa` (~2.2 GB). Install it using **LiveContainer**, **TrollStore**, **SideStore**, or **AltStore** (devices with ≥ 6 GB RAM recommended, tested on iPhone 15 Pro with A17 Pro).

---

## 🎮 Mobile Controls & HUD

- **Left Virtual Stick**: Smooth movement, strictly isolated from camera aiming (no crosshair passthrough), **auto-sprints** when pushed past 50% forward deflection.
- **Right Screen Drag**: Camera aiming with tuned touch sensitivity.
- **Live HUD Skill Tiles (`M1`, `M2`, `SHIFT`, `ULT`)**: Mirror your active survivor's real HUD icons (including dynamic overrides like Void Fiend, Captain, Mul-T, Railgunner, Heretic) with vertical cooldown fill, countdown seconds, and multi-charge badges.
- **Contextual `USE` (Interact) Button**: Yellow hand-touching-circle icon that **auto-appears only when an interactable prompt is active**.
- **Contextual `EQ` (Equipment) Button**: Live equipment icon + cooldown that **auto-appears only when you hold an equipment**.
- **Green `RUN` Button**: Built-in sprint runner icon tinted green when sprinting.
- **Layout Editor**: Tap **MENU → EDIT LAYOUT** while paused to drag any control anywhere inside the safe area, then **SAVE**, **RESET**, or **CANCEL**.

---

## 🏗️ Architecture Overview

```text
├── build_ror2_ios.sh              # One-command automated PC -> iOS .ipa builder
├── scripts/
│   └── convert_bundles.py         # Parallel AssetBundle + Metal Shader + ASTC converter
├── native/ios_plugins/            # RoR2IOSPlugins.m (logging/RAM) & RoR2Swap.m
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

---

## 🙏 Credits & Acknowledgments

- **[carot1209/ror2-ios](https://github.com/carot1209/ror2-ios)** — Original RoR2 iOS conversion toolkit (`BundleConv`, `ShaderGraft`, `DataConv`, `R2Patcher`, `GameShell`, `RoR2Swap.m`).
- **[Unity-Technologies/HLSLcc](https://github.com/Unity-Technologies/HLSLcc)** — DXBC → Metal Shading Language transpiler.
- **[LevTeam/MacosHealthbarsFix](https://thunderstore.io/package/LevTeam/MacosHealthbarsFix/)** — Inspiration for the Apple Silicon / Metal enemy health bar fix.
- **Hopoo Games / Gearbox** — Creators of *Risk of Rain 2*. Please support the developers and only convert your own legally owned copy.
