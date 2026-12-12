#!/bin/sh
# Packages the UnrealToolkit test project for the web (UE 5.9 Wasm, Development) into UnrealToolkit/Export/Wasm.
# The recipe is the engine's (Engine/Platforms/Wasm/Docs/GettingStarted.md section 3): build, cook, stage, pak, IoStore,
# package, archive. Chunking comes from the project's settings (bGenerateChunks plus the Primary Asset Labels): chunk 0 is
# the start-up download, chunks 1 and 2 (levels 2 and 3) are late chunks the page fetches after the game is ready.
#
# Usage: sh UnrealToolkit/Tools/package-wasm.sh [extra BuildCookRun switches]
#   Code-only change, no recook:  sh UnrealToolkit/Tools/package-wasm.sh -skipcook
#   A separate export, e.g. bt-optimize's working copy of a level added to the cooked maps (MapsToCook stays as it is):
#     EXPORT_DIR=$PWD/UnrealToolkit/Export-Optimized sh UnrealToolkit/Tools/package-wasm.sh \
#       -map=/Game/Maps/Lvl_Test01+/Game/Maps/Lvl_Test02+/Game/Maps/Lvl_Test03+/Game/Maps/Lvl_Test01_Optimized
# Environment: UE_ROOT (default /Volumes/External/UnrealEngine/UE_5.9), WASM_EMSDK_ROOT (default ~/emsdk, emscripten 6.0.10),
# EXPORT_DIR (absolute archive folder; default UnrealToolkit/Export, so the game lands in UnrealToolkit/Export/Wasm).
set -eu

TOOLS_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLKIT_DIR=$(cd "$TOOLS_DIR/.." && pwd)
UE_ROOT=${UE_ROOT:-/Volumes/External/UnrealEngine/UE_5.9}
PROJECT_FILE="$TOOLKIT_DIR/TestProject/TestProject.uproject"
EXPORT_DIR=${EXPORT_DIR:-$TOOLKIT_DIR/Export}

export WASM_EMSDK_ROOT=${WASM_EMSDK_ROOT:-$HOME/emsdk}

# The Wasm target platform is an optional engine component (the launcher's "platform_Wasm" install option). Without it
# the engine cannot package web builds, and a launcher update can leave it unselected, so check before a long build.
WASM_PLATFORM_DIR="$UE_ROOT/Engine/Platforms/Wasm"
if [ ! -f "$WASM_PLATFORM_DIR/Build/Tools/web/serve.py" ] || [ ! -f "$WASM_PLATFORM_DIR/Docs/GettingStarted.md" ]; then
    cat >&2 <<WARNING
WARNING: the Unreal Engine at $UE_ROOT does not have the Wasm target platform installed, so it cannot package web builds.
Enable it in the Epic Games Launcher: Unreal Engine > Library > the engine version's dropdown arrow > Options >
Target Platforms > tick Wasm > Apply, and wait for the download to finish. (A source build: build its Wasm platform.)
WARNING
    exit 1
fi

"$UE_ROOT/Engine/Build/BatchFiles/RunUAT.sh" BuildCookRun \
    -project="$PROJECT_FILE" -platform=Wasm -clientconfig=Development \
    -build -cook -stage -pak -iostore -package \
    -archive -archivedirectory="$EXPORT_DIR/Wasm" \
    -unattended -utf8output -nop4 "$@"

# Packaging archives the engine's serve.py beside the game; the toolkit's copy adds --allow-origin (CORS and Private
# Network Access for the App Builder's preview), so it replaces the engine's after every package
cp "$TOOLS_DIR/serve.py" "$EXPORT_DIR/serve.py"
echo "Replaced the export server $EXPORT_DIR/serve.py with the toolkit's copy ($TOOLS_DIR/serve.py, adds --allow-origin)"

echo "Packaged: $EXPORT_DIR/Wasm (serve it with sh $TOOLS_DIR/serve-export.sh)"
