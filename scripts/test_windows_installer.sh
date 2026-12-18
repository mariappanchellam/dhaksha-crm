#!/usr/bin/env bash
# Tests the Windows setup program on Linux under Wine: silent install, the files and the stored
# server address, the program starts and keeps running, silent uninstall.
#   scripts/test_windows_installer.sh build/DhakshaCRM-Setup.exe [screenshot.png]
# Needs: wine with 32-bit support (the setup program's own stub is 32-bit), xvfb; ImageMagick for the optional screenshot.
set -euo pipefail
SETUP="$(readlink -f "$1")"; SHOT="${2:-}"
WORK="$(mktemp -d)"; trap 'rm -rf "$WORK"' EXIT
WINE="$(command -v wine)"
# A clean environment: Wine can crash on unusual variables of the calling shell.
run() { env -i HOME="$WORK" PATH=/usr/bin:/bin USER="${USER:-user}" WINEPREFIX="$WORK/prefix" WINEDEBUG=-all WINEDLLOVERRIDES="mscoree,mshtml=" DISPLAY="${DISPLAY:-}" XAUTHORITY="${XAUTHORITY:-}" "$@"; }
export -f run 2>/dev/null || true
inner() {
    run "$WINE" wineboot -i >/dev/null 2>&1 || true
    run "$WINE" "$SETUP" /S /SERVER=https://crm.example.test
    DIR="$WORK/prefix/drive_c/users/${USER:-user}/AppData/Local/Programs/Dhaksha CRM"
    [ -d "$DIR" ] || DIR="$(find "$WORK/prefix/drive_c/users" -type d -name 'Dhaksha CRM' | head -1)"
    for f in dhaksha_crm.exe Qt6Quick.dll Qt6Network.dll platforms/qwindows.dll tls/qschannelbackend.dll qml/QtQuick/Controls/Material/qmldir libstdc++-6.dll uninstall.exe; do
        [ -e "$DIR/$f" ] || { echo "missing after install: $f"; exit 1; }
    done
    run "$WINE" reg query 'HKCU\Software\Dhaksha\DhakshaCRM' /v serverUrl | tr -d '\r' | grep -q 'https://crm.example.test' || { echo "server address was not stored"; exit 1; }
    find "$WORK/prefix/drive_c/users" -name 'Dhaksha CRM.lnk' | grep -q . || { echo "shortcut missing"; exit 1; }
    echo "installed: $(find "$DIR" -type f | wc -l) files"
    # the program's own start-up test: the screens load and HTTPS is available (catches missing DLLs and QML modules)
    RESULT="$WORK/prefix/drive_c/selftest.txt"
    (cd "$DIR" && run QT_QUICK_BACKEND="${QT_QUICK_BACKEND:-software}" "$WINE" dhaksha_crm.exe --selftest 'C:\selftest.txt') || { echo "the application's self-test failed:"; cat "$RESULT" 2>/dev/null; exit 1; }
    cat "$RESULT"
    # and it stays open as a normal window
    (cd "$DIR" && run QT_QUICK_BACKEND="${QT_QUICK_BACKEND:-software}" "$WINE" dhaksha_crm.exe >"$WORK/app.log" 2>&1 &)
    sleep "${STARTUP_SECONDS:-15}"
    if ! run "$WINE" tasklist | grep -qi 'dhaksha_crm.exe'; then echo "the application closed by itself:"; cat "$WORK/app.log"; exit 1; fi
    if [ -n "$SHOT" ] && command -v import >/dev/null; then import -window root "$SHOT" && echo "screenshot: $SHOT"; fi
    echo "the application is running"
    run "$WINE" taskkill /F /IM dhaksha_crm.exe >/dev/null 2>&1 || true
    sleep 2
    (cd "$DIR" && run "$WINE" uninstall.exe /S "_?=C:\\users\\${USER:-user}\\AppData\\Local\\Programs\\Dhaksha CRM") || true
    sleep 2
    [ ! -e "$DIR/dhaksha_crm.exe" ] || { echo "uninstall left the program behind"; exit 1; }
    run "$WINE" wineserver -k >/dev/null 2>&1 || true
    echo "Installer test passed"
}
if [ -z "${DISPLAY:-}" ]; then
    export SETUP SHOT WORK WINE
    exec xvfb-run -a -s "-screen 0 1280x800x24" bash -c "$(declare -f run inner); inner"
fi
inner
