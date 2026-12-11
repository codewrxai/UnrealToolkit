#!/bin/sh
# Builds or edits an Unreal level from a JSON scene file in a headless editor (no window, no GPU): build_level.py
# documents the scene file. The project's editor modules must be compiled first (a C++ project:
# Engine/Build/BatchFiles/<Mac|Linux>/Build.sh <Project>Editor <Mac|Linux> Development -Project=<abs .uproject>).
#
# Usage: sh UnrealToolkit/Tools/build-level.sh <scene.json> [<Project>.uproject]   (default: the test project)
#   then package:  sh UnrealToolkit/Tools/package-wasm.sh   and open  index.html?args=/Game/<path-to-level>
# Environment: UE_ROOT (default /Volumes/External/UnrealEngine/UE_5.9), BUILD_LEVEL_LOG (default: a temporary file).
# Exit status 0 only when the run's last BUILDLEVEL line is "BUILDLEVEL DONE ok".
set -eu

TOOLS_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLKIT_DIR=$(cd "$TOOLS_DIR/.." && pwd)
UE_ROOT=${UE_ROOT:-/Volumes/External/UnrealEngine/UE_5.9}

if [ $# -lt 1 ]; then
    echo "Usage: sh $0 <scene.json> [<Project>.uproject]" >&2
    exit 2
fi
SCENE_FILE=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
PROJECT_FILE=${2:-$TOOLKIT_DIR/TestProject/TestProject.uproject}
case "$PROJECT_FILE" in /*) ;; *) PROJECT_FILE=$(pwd)/$PROJECT_FILE ;; esac

case "$(uname -s)" in
    Darwin) EDITOR_COMMAND="$UE_ROOT/Engine/Binaries/Mac/UnrealEditor-Cmd" ;;
    *) EDITOR_COMMAND="$UE_ROOT/Engine/Binaries/Linux/UnrealEditor-Cmd" ;;
esac
for required in "$SCENE_FILE" "$PROJECT_FILE" "$EDITOR_COMMAND"; do
    if [ ! -f "$required" ]; then
        echo "Not found: $required" >&2
        exit 1
    fi
done

LOG_FILE=${BUILD_LEVEL_LOG:-${TMPDIR:-/tmp}/build-level-$$.log}
echo "Building $(basename "$SCENE_FILE") into $(basename "$PROJECT_FILE") (log: $LOG_FILE)"
UNREAL_TOOLKIT_SCENE="$SCENE_FILE" "$EDITOR_COMMAND" "$PROJECT_FILE" -run=pythonscript -script="$TOOLS_DIR/build_level.py" \
    -EnablePlugins=PythonScriptPlugin,EditorScriptingUtilities -unattended -nosplash -nullrhi -abslog="$LOG_FILE" \
    > /dev/null 2>&1 || true

grep -h "BUILDLEVEL" "$LOG_FILE" | sed 's/^.*BUILDLEVEL/BUILDLEVEL/' || true
LAST_LINE=$(grep -h "BUILDLEVEL DONE" "$LOG_FILE" | tail -1 || true)
case "$LAST_LINE" in
    *"BUILDLEVEL DONE ok"*) exit 0 ;;
    "") echo "The editor stopped before the script finished: see $LOG_FILE (stale editor modules? rebuild <Project>Editor)" >&2; exit 1 ;;
    *) exit 1 ;;
esac
