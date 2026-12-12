#!/bin/sh
# Serves the packaged test game (UnrealToolkit/Export/Wasm) with the serve.py that packaging archives beside it
# (UnrealToolkit/Export/serve.py, next to play-testproject.sh; replaced by the toolkit's Tools/serve.py when it differs), so serving needs only the export, never an engine
# install. It sends the headers the game needs inside an embedding page: COOP same-origin, COEP require-corp and
# CORP cross-origin (Docs/Deploy.md), and answers byte-range requests and the .br files. One JSON line per response
# goes to UnrealToolkit/Export/serve-log.jsonl (outside the served folder): the live bridge test reads it to prove
# the late chunks are not part of the start-up download.
#
# Usage: sh UnrealToolkit/Tools/serve-export.sh [port]   (default 8900, then http://localhost:8900/index.html)
# Environment: EXPORT_DIR (absolute archive folder; default UnrealToolkit/Export, as in package-wasm.sh).
set -eu

TOOLS_DIR=$(cd "$(dirname "$0")" && pwd)
TOOLKIT_DIR=$(cd "$TOOLS_DIR/.." && pwd)
EXPORT_DIR=${EXPORT_DIR:-$TOOLKIT_DIR/Export}
PORT=${1:-8900}
EXPORT_ROOT="$EXPORT_DIR/Wasm"
SERVER_SCRIPT="$EXPORT_DIR/serve.py"
RESPONSE_LOG="$EXPORT_DIR/serve-log.jsonl"

if [ ! -f "$EXPORT_ROOT/index.html" ]; then
    echo "No packaged game at $EXPORT_ROOT: run sh $TOOLS_DIR/package-wasm.sh first" >&2
    exit 1
fi
# An export packaged another way (the editor's Package Project) carries the engine's serve.py, without --allow-origin
if ! cmp -s "$TOOLS_DIR/serve.py" "$SERVER_SCRIPT"; then
    cp "$TOOLS_DIR/serve.py" "$SERVER_SCRIPT"
    echo "Replaced the export server $SERVER_SCRIPT with the toolkit's copy ($TOOLS_DIR/serve.py, adds --allow-origin)"
fi

# serve.py needs Python 3.10 or newer
PYTHON=$(command -v python3 || true)
if [ -z "$PYTHON" ] || ! "$PYTHON" -c 'import sys; sys.exit(sys.version_info < (3, 10))'; then
    echo "serve.py needs Python 3.10 or newer as python3 on PATH" >&2
    exit 1
fi
exec "$PYTHON" -I -B "$SERVER_SCRIPT" --root "$EXPORT_ROOT" --port "$PORT" --log-json "$RESPONSE_LOG"
