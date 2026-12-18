#!/usr/bin/env bash
# Tries the Linux packages on this machine, on a hidden X11 screen (needs xvfb).
#   scripts/test_linux_packages.sh <DhakshaCRM-linux-x64.tar.gz> [dhaksha-crm_..._amd64.deb]
# tar.gz: unpacks, installs into a temporary home with a server address, checks the menu entry and the stored
# address, runs the self-test on X11, checks that the window stays open, removes it again.
# .deb (needs root, really installs and removes the package): installs with apt, runs the self-test, removes.
set -euo pipefail
TAR="$(realpath "$1")"; DEB="${2:+$(realpath "$2")}"
WORK="$(mktemp -d)"; trap 'kill $XVFB 2>/dev/null || true; rm -rf "$WORK"' EXIT
Xvfb :97 -screen 0 1280x800x24 >/dev/null 2>&1 & XVFB=$!
sleep 1
run() { env -i HOME="$WORK/home" DISPLAY=:97 QT_QPA_PLATFORM=xcb LANG=C.UTF-8 PATH=/usr/bin:/bin "$@"; }
check() { if "${@:2}"; then echo "  ok: $1"; else echo "  FAILED: $1"; exit 1; fi; }

echo "tar.gz"
mkdir -p "$WORK/home" "$WORK/unpacked"
tar -C "$WORK/unpacked" -xzf "$TAR"
run "$WORK/unpacked/DhakshaCRM/install.sh" crm.example.in >/dev/null
APP="$WORK/home/.local/opt/dhaksha-crm/dhaksha_crm"
check "program installed" test -x "$APP"
check "menu entry points at the program" grep -q "Exec=\"$APP\"" "$WORK/home/.local/share/applications/dhaksha-crm.desktop"
check "icon installed" test -f "$WORK/home/.local/share/icons/hicolor/256x256/apps/dhaksha-crm.png"
check "server address stored" grep -q "serverUrl=crm.example.in" "$WORK/home/.config/Dhaksha/DhakshaCRM.conf"
check "no library missing" bash -c "! find '$WORK/home/.local/opt/dhaksha-crm' -name '*.so*' -o -name dhaksha_crm | xargs ldd 2>/dev/null | grep 'not found'"
rm -rf "$WORK/unpacked"     # the installed copy must not depend on the unpacked one
run "$APP" --selftest "$WORK/selftest.txt" 2>"$WORK/selftest.err" || true
check "self-test on X11 ($(tr '\n' ';' < "$WORK/selftest.txt"))" grep -qx ok "$WORK/selftest.txt"
run "$APP" 2>"$WORK/run.err" & PID=$!
sleep 5
check "window stays open" kill -0 $PID
if [ -n "${SHOT:-}" ] && command -v import >/dev/null; then DISPLAY=:97 import -window root "$SHOT"; fi
kill $PID; wait $PID 2>/dev/null || true
run "$WORK/home/.local/opt/dhaksha-crm/install.sh" --remove >/dev/null
check "removed" bash -c "! test -e '$APP' && ! test -e '$WORK/home/.local/share/applications/dhaksha-crm.desktop'"

if [ -n "$DEB" ]; then
    echo ".deb"
    apt-get install -y -q "$DEB" >"$WORK/apt.log" 2>&1 || { cat "$WORK/apt.log"; exit 1; }
    check "command installed" test -x /usr/bin/dhaksha-crm
    check "menu entry installed" test -f /usr/share/applications/dhaksha-crm.desktop
    run dhaksha-crm --selftest "$WORK/selftest2.txt" 2>/dev/null || true
    check "self-test on X11 ($(tr '\n' ';' < "$WORK/selftest2.txt"))" grep -qx ok "$WORK/selftest2.txt"
    apt-get remove -y -q dhaksha-crm >"$WORK/apt.log" 2>&1
    check "removed" bash -c "! test -e /opt/dhaksha-crm/dhaksha_crm"
fi
echo "Linux package test passed"
