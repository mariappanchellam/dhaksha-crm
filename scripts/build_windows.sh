#!/usr/bin/env bash
# Builds the Windows installer of the Dhaksha CRM application, on Linux.
# Needs (Ubuntu): g++-mingw-w64-x86-64-posix nsis ninja-build cmake, a desktop Qt kit and Qt's MinGW kit for
# Windows of the same version (scripts/fetch_qt_windows.py downloads the latter).
#   QT_WINDOWS=~/Qt/6.11.1/mingw_64 QT_DESKTOP=~/Qt/6.11.1/gcc_64 scripts/build_windows.sh [version-code]
# Result: build/DhakshaCRM-Setup.exe and build/DhakshaCRM-windows-x64.zip (the same files without installation).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
: "${QT_WINDOWS:?Set QT_WINDOWS to the Qt MinGW kit for Windows, e.g. ~/Qt/6.11.1/mingw_64}"
: "${QT_DESKTOP:?Set QT_DESKTOP to the matching desktop Qt kit}"
VERSION_CODE="${1:-1}"
BUILD="${BUILD_DIR:-$ROOT/build/windows}"
OUT="${OUT_DIR:-$ROOT/build}"
cmake -S "$ROOT/app" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_TOOLCHAIN_FILE="$ROOT/app/windows/mingw-toolchain.cmake" \
    -DCMAKE_PREFIX_PATH="$QT_WINDOWS" -DCMAKE_FIND_ROOT_PATH="$QT_WINDOWS" -DQT_HOST_PATH="$QT_DESKTOP" \
    -DCRM_APP_VERSION_CODE="$VERSION_CODE"
cmake --build "$BUILD"
python3 "$ROOT/scripts/deploy_windows.py" "$BUILD/dhaksha_crm.exe" "$QT_WINDOWS" "$BUILD/package/DhakshaCRM"
mkdir -p "$OUT"
(cd "$ROOT/app/windows" && makensis -V2 -DSRC="$BUILD/package/DhakshaCRM" -DVERSION="1.0.$VERSION_CODE" -DOUT="$OUT/DhakshaCRM-Setup.exe" installer.nsi)
(cd "$BUILD/package" && rm -f "$OUT/DhakshaCRM-windows-x64.zip" && zip -r -q "$OUT/DhakshaCRM-windows-x64.zip" DhakshaCRM)
ls -la "$OUT/DhakshaCRM-Setup.exe" "$OUT/DhakshaCRM-windows-x64.zip"
