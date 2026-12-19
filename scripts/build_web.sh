#!/usr/bin/env bash
# Builds the Dhaksha CRM application for the browser (Qt for WebAssembly) and collects the files the
# server publishes with --web-root into build/web.
# Needs Qt's WebAssembly (single-threaded) kit and the Emscripten version that Qt version asks for (4.0.7 for Qt 6.11).
#   source /path/to/emsdk/emsdk_env.sh
#   QT_WASM=~/Qt/6.11.1/wasm_singlethread QT_DESKTOP=~/Qt/6.11.1/gcc_64 scripts/build_web.sh [version-code]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
: "${QT_WASM:?Set QT_WASM to the Qt WebAssembly kit, e.g. ~/Qt/6.11.1/wasm_singlethread}"
: "${QT_DESKTOP:?Set QT_DESKTOP to the matching desktop Qt kit, e.g. ~/Qt/6.11.1/gcc_64}"
VERSION_CODE="${1:-1}"
BUILD="${BUILD_DIR:-$ROOT/build/wasm}"
WEB="${WEB_DIR:-$ROOT/build/web}"
"$QT_WASM/bin/qt-cmake" -S "$ROOT/app" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DQT_HOST_PATH="$QT_DESKTOP" -DCRM_APP_VERSION_CODE="$VERSION_CODE"
cmake --build "$BUILD" --target dhaksha_crm
rm -rf "$WEB" && mkdir -p "$WEB"
cp "$ROOT/app/web/index.html" "$BUILD/dhaksha_crm.js" "$BUILD/dhaksha_crm.wasm" "$BUILD/qtloader.js" "$WEB/"
cp "$ROOT/app/linux/dhaksha-crm.png" "$WEB/icon.png"
# Pre-compressed: the server sends the .gz files to browsers (about 4 times smaller download).
gzip -9 -k "$WEB/dhaksha_crm.wasm" "$WEB/dhaksha_crm.js"
du -sh "$WEB"; ls -la "$WEB"
echo "Start the server with:  dhaksha_crm_server --web-root $WEB"
