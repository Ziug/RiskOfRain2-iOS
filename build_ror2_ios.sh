#!/usr/bin/env bash
# ==============================================================================
# Risk of Rain 2 -> iOS Automated Builder (Enhanced Edition)
# Built on top of https://github.com/carot1209/ror2-ios
#
# Converts YOUR legally owned PC copy of Risk of Rain 2 into an iOS .ipa with:
#   - Native ARM64 Wwise audio engine (music, 3D spatial SFX, distance culling)
#   - Full touch controls + live HUD skill/equipment icons, cooldowns & layout editor
#   - Apple Metal TBDR depth/shader fixes + enemy health bar fix
#   - DLC1 (Survivors of the Void) + DLC2 (Seekers of the Storm) support
#   - iPhone thermal & battery optimizations + ~2-minute incremental rebuilds
#
# NEVER modifies your PC game directory (read-only).
# ==============================================================================
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
GAME_DIR=""
UNITY_APP="${R2_UNITY_APP:-/Applications/Unity/Hub/Editor/2021.3.33f1/Unity.app}"
WORK_DIR="$SCRIPT_DIR/build_out"
NATIVE_DIR="${R2_NATIVE_DIR:-$SCRIPT_DIR/native_bins}"
BUNDLES_DIR=""
DATA_METAL_DIR=""
VERSION="1.13"
VERIFY_ONLY=0

usage() {
  cat <<EOF
Usage: ./build_ror2_ios.sh --game "<path/to/Risk of Rain 2>" [options]

Required:
  --game <path>         Path to PC "Risk of Rain 2" or "Risk of Rain 2_Data" directory (read-only)

Options:
  --unity <Unity.app>   Path to Unity 2021.3.33f1 Unity.app (default: $UNITY_APP)
  --work <dir>          Output/workspace directory (default: ./build_out)
  --native-dir <dir>    Directory with hlslcc_cli, libastcenc.dylib, libTexture2DDecoderNative.dylib
  --bundles-dir <dir>   Reuse an existing converted iOS bundles_lz4 directory (skips bundle conversion)
  --data-metal <dir>    Reuse an existing converted data_metal directory
  --version <ver>       IPA CFBundleShortVersionString (default: $VERSION)
  --verify-only         Build tools, patch DLLs, generate GameShell, and verify C#/ARM64 compile only
  -h, --help            Show this help message
EOF
}

while [[ $# -gt 0 ]]; do
  case "$1" in
    --game)        GAME_DIR="$2"; shift 2 ;;
    --unity)       UNITY_APP="$2"; shift 2 ;;
    --work)        WORK_DIR="$2"; shift 2 ;;
    --native-dir)  NATIVE_DIR="$2"; shift 2 ;;
    --bundles-dir) BUNDLES_DIR="$2"; shift 2 ;;
    --data-metal)  DATA_METAL_DIR="$2"; shift 2 ;;
    --version)     VERSION="$2"; shift 2 ;;
    --verify-only) VERIFY_ONLY=1; shift ;;
    -h|--help)     usage; exit 0 ;;
    *)             echo "Unknown option: $1" >&2; usage; exit 1 ;;
  esac
done

if [[ -z "$GAME_DIR" ]]; then
  echo "ERROR: --game is required." >&2
  usage
  exit 1
fi

# Resolve Risk of Rain 2_Data automatically
if [[ -d "$GAME_DIR/Risk of Rain 2_Data" ]]; then
  GAME_DATA="$(cd "$GAME_DIR/Risk of Rain 2_Data" && pwd)"
elif [[ -d "$GAME_DIR/Managed" && -f "$GAME_DIR/ScriptingAssemblies.json" ]]; then
  GAME_DATA="$(cd "$GAME_DIR" && pwd)"
else
  echo "ERROR: Could not find 'Risk of Rain 2_Data/Managed' under: $GAME_DIR" >&2
  exit 1
fi

# Prerequisite checks
for cmd in dotnet python3 rsync; do
  command -v "$cmd" >/dev/null 2>&1 || { echo "ERROR: Missing required tool '$cmd'" >&2; exit 1; }
done
if [[ "$VERIFY_ONLY" -eq 0 ]]; then
  for cmd in xcodebuild vtool codesign zip; do
    command -v "$cmd" >/dev/null 2>&1 || { echo "ERROR: Missing required macOS/Xcode tool '$cmd'" >&2; exit 1; }
  done
  if [[ ! -x "$UNITY_APP/Contents/MacOS/Unity" ]]; then
    echo "ERROR: Unity 2021.3.33f1 not found at: $UNITY_APP (pass --unity /path/to/Unity.app)" >&2
    exit 1
  fi
fi

mkdir -p "$WORK_DIR"
WORK_DIR="$(cd "$WORK_DIR" && pwd)"
TOOLS_BIN="$WORK_DIR/bin"
PATCHED_DLLS="$WORK_DIR/patched_dlls"
GAMESHELL="$WORK_DIR/GameShell"
BUNDLES_OUT="${BUNDLES_DIR:-$WORK_DIR/bundles_lz4}"
DATA_METAL_OUT="${DATA_METAL_DIR:-$WORK_DIR/data_metal}"

export DOTNET_ROLL_FORWARD=Major
export R2_UNITY_APP="$UNITY_APP"
export R2_NATIVE_DIR="$NATIVE_DIR"
export R2_WWISE_API_C="$SCRIPT_DIR/tools/GameShell/wwise_runtime/r2_wwise_api.c"

T0=$(date +%s)
echo "============================================================"
echo " Risk of Rain 2 -> iOS Builder (v$VERSION)"
echo " Game Data  : $GAME_DATA (read-only)"
echo " Work Dir   : $WORK_DIR"
echo " Unity.app  : $UNITY_APP"
echo " Verify Only: $VERIFY_ONLY"
echo "============================================================"

echo "=== [1/6] Building .NET Patching & Conversion Tools ==="
dotnet build "$SCRIPT_DIR/tools/R2Patcher/R2Patcher.csproj" -c Release -o "$TOOLS_BIN/R2Patcher" -v q
dotnet build "$SCRIPT_DIR/tools/BundleConv/BundleConv.csproj" -c Release -o "$TOOLS_BIN/BundleConv" -v q
dotnet build "$SCRIPT_DIR/tools/ShaderGraft/ShaderGraft.csproj" -c Release -o "$TOOLS_BIN/ShaderGraft" -v q
dotnet build "$SCRIPT_DIR/tools/BundlePack/BundlePack.csproj" -c Release -o "$TOOLS_BIN/BundlePack" -v q
dotnet build "$SCRIPT_DIR/tools/DataConv/DataConv.csproj" -c Release -o "$TOOLS_BIN/DataConv" -v q
echo "  All 5 .NET tools built cleanly."

echo "=== [2/6] Patching Managed DLLs (R2Patcher) ==="
"$TOOLS_BIN/R2Patcher/R2Patcher" "$GAME_DATA/Managed" "$PATCHED_DLLS"

echo "=== [3/6] Generating / Updating Unity GameShell Project ==="
if [[ ! -d "$GAMESHELL/Assets/Plugins/Game" ]]; then
  python3 "$SCRIPT_DIR/tools/GameShell/tao_project.py" "$GAME_DATA" "$GAMESHELL" "$PATCHED_DLLS"
else
  rsync -c "$PATCHED_DLLS/"*.dll "$GAMESHELL/Assets/Plugins/Game/"
  rsync -c "$PATCHED_DLLS/AkStub.c" "$GAMESHELL/Assets/Plugins/iOS/AkStub.c"
  rsync -rc "$SCRIPT_DIR/tools/GameShell/RoR2iOS/" "$GAMESHELL/Assets/RoR2iOS/"
  rsync -rc "$SCRIPT_DIR/tools/GameShell/wwise_runtime/" "$GAMESHELL/Assets/Plugins/iOS/wwise_runtime/"
  rsync -c "$SCRIPT_DIR/tools/GameShell/Editor/ShellBuild.cs" "$GAMESHELL/Assets/Editor/ShellBuild.cs"
  echo "  Updated existing GameShell incrementally."
fi

if [[ "$VERIFY_ONLY" -eq 1 ]]; then
  echo "=== [VERIFY] Cross-compiling native ARM64 Wwise audio runtime (iOS SDK) ==="
  if command -v xcrun >/dev/null 2>&1; then
    for src in r2_bnk.c r2_mixer.c r2_wwise_api.c; do
      xcrun --sdk iphoneos clang -arch arm64 -Os -Wall -Wextra -c \
        "$GAMESHELL/Assets/Plugins/iOS/wwise_runtime/$src" -o "$WORK_DIR/${src}.o"
      rm -f "$WORK_DIR/${src}.o"
    done
    xcrun --sdk iphoneos clang -arch arm64 -Os -fobjc-arc -c \
      "$GAMESHELL/Assets/Plugins/iOS/wwise_runtime/r2_audio_ios.m" -o "$WORK_DIR/r2_audio_ios.o"
    rm -f "$WORK_DIR/r2_audio_ios.o"
    echo "  Native ARM64 Wwise runtime compiled with 0 errors."
  fi
  echo "=== VERIFY-ONLY PASSED in $(( $(date +%s) - T0 ))s ==="
  exit 0
fi

echo "=== [4/6] Converting AssetBundles & Shaders (PC DX11/BC -> iOS Metal/ASTC) ==="
if [[ ! -d "$BUNDLES_OUT" ]] || [[ $(find "$BUNDLES_OUT" -maxdepth 1 -name '*.bundle' | wc -l) -lt 100 ]]; then
  python3 "$SCRIPT_DIR/scripts/convert_bundles.py" \
    --src "$GAME_DATA/StreamingAssets/aa/StandaloneWindows64" \
    --out "$BUNDLES_OUT" \
    --tmp "$WORK_DIR/tmp_bundles" \
    --tools-bin "$TOOLS_BIN" \
    --hlslcc "$NATIVE_DIR/hlslcc_cli" \
    --native-dir "$NATIVE_DIR"
else
  echo "  Reusing converted bundles in $BUNDLES_OUT ($(find "$BUNDLES_OUT" -maxdepth 1 -name '*.bundle' | wc -l | tr -d ' ') bundles)."
fi

if [[ ! -d "$DATA_METAL_OUT" ]] || [[ ! -f "$DATA_METAL_OUT/globalgamemanagers" ]]; then
  mkdir -p "$DATA_METAL_OUT"
  "$TOOLS_BIN/DataConv/DataConv" "$GAME_DATA" "$DATA_METAL_OUT" "$NATIVE_DIR/hlslcc_cli" "$WORK_DIR/tmp_dataconv"
else
  echo "  Reusing converted data_metal in $DATA_METAL_OUT."
fi

echo "=== [5/6] Unity iOS Incremental Build + Xcode Release Build ==="
"$UNITY_APP/Contents/MacOS/Unity" -batchmode -nographics -quit -buildTarget iOS \
  -projectPath "$GAMESHELL" -executeMethod ShellBuild.IOS -logFile "$WORK_DIR/unity_build.log"
grep '\[SHELL\]' "$WORK_DIR/unity_build.log" | tail -n 5 || true

XCODE_DIR="$WORK_DIR/xcode_ror2"
if [[ ! -d "$XCODE_DIR/Unity-iPhone.xcodeproj" ]]; then
  python3 "$SCRIPT_DIR/tools/GameShell/ghep_ban.py" "$GAMESHELL/Build/ios" "$DATA_METAL_OUT" "$GAME_DATA" "$XCODE_DIR" --ban "$VERSION"
else
  rsync -rc --delete "$GAMESHELL/Build/ios/Classes/Native/" "$XCODE_DIR/Classes/Native/"
  rsync -rc --delete "$GAMESHELL/Build/ios/Data/Managed/" "$XCODE_DIR/Data/Managed/"
  rsync -rc "$GAMESHELL/Build/ios/Libraries/Plugins/iOS/" "$XCODE_DIR/Libraries/Plugins/iOS/"
  for f in ScriptingAssemblies.json RuntimeInitializeOnLoads.json; do
    [[ -f "$GAMESHELL/Build/ios/Data/$f" ]] && rsync -c "$GAMESHELL/Build/ios/Data/$f" "$XCODE_DIR/Data/$f"
  done
  python3 - "$GAMESHELL/Build/ios/Unity-iPhone.xcodeproj/project.pbxproj" "$XCODE_DIR/Unity-iPhone.xcodeproj/project.pbxproj" "$XCODE_DIR/Info.plist" "$VERSION" <<'PY'
import sys, os
src = open(sys.argv[1], encoding="utf-8").read().replace("PRODUCT_BUNDLE_IDENTIFIER = local.ror2shell.ios;", "PRODUCT_BUNDLE_IDENTIFIER = local.ror2.ios;")
if not os.path.exists(sys.argv[2]) or open(sys.argv[2], encoding="utf-8").read() != src:
    open(sys.argv[2], "w", encoding="utf-8", newline="\n").write(src)
ps = open(sys.argv[3], encoding="utf-8").read()
j0 = ps.index("<string>", ps.index("<key>CFBundleShortVersionString</key>"))
j1 = ps.index("</string>", j0)
nps = ps[:j0] + "<string>" + sys.argv[4] + ps[j1:]
if nps != ps:
    open(sys.argv[3], "w", encoding="utf-8", newline="\n").write(nps)
PY
fi

T_XC=$(date +%s)
xcodebuild -project "$XCODE_DIR/Unity-iPhone.xcodeproj" \
  -scheme Unity-iPhone -configuration Release -sdk iphoneos \
  -derivedDataPath "$WORK_DIR/dd" \
  CODE_SIGN_IDENTITY="" CODE_SIGNING_REQUIRED=NO CODE_SIGNING_ALLOWED=NO \
  DEBUG_INFORMATION_FORMAT=dwarf COMPILER_INDEX_STORE_ENABLE=NO ONLY_ACTIVE_ARCH=YES ENABLE_BITCODE=NO \
  -quiet
echo "  xcodebuild finished in $(( $(date +%s) - T_XC ))s"

echo "=== [6/6] Packaging IPA ==="
APP="$WORK_DIR/dd/Build/Products/Release-iphoneos/RoR2Shell.app"
vtool -set-build-version ios 15.0 18.0 -replace -output "$APP/RoR2Shell" "$APP/RoR2Shell"
vtool -set-build-version ios 15.0 18.0 -replace -output "$APP/Frameworks/UnityFramework.framework/UnityFramework" "$APP/Frameworks/UnityFramework.framework/UnityFramework"
codesign --force --sign - "$APP/Frameworks/UnityFramework.framework/UnityFramework"
codesign --force --sign - "$APP"

rm -rf "$WORK_DIR/ipa_stage" "$WORK_DIR/app_base.ipa" "$WORK_DIR/RiskOfRain2_iOS_full.ipa"
mkdir -p "$WORK_DIR/ipa_stage/Payload"
cp -R "$APP" "$WORK_DIR/ipa_stage/Payload/"
(cd "$WORK_DIR/ipa_stage" && zip -qr "$WORK_DIR/app_base.ipa" Payload)
python3 "$SCRIPT_DIR/tools/GameShell/ghep_ipa.py" "$WORK_DIR/app_base.ipa" "$BUNDLES_OUT" "$GAME_DATA" "$WORK_DIR/RiskOfRain2_iOS_full.ipa"
ls -lh "$WORK_DIR/RiskOfRain2_iOS_full.ipa"
echo "=== DONE v$VERSION in $(( $(date +%s) - T0 ))s ==="
