#!/usr/bin/env bash
# Builds the Linux packages of the Dhaksha CRM application (x86-64).
# Needs: cmake ninja-build g++ patchelf dpkg-deb, OpenGL headers (libgl-dev) and a desktop Qt kit; the X11 helper
# libraries that are taken along must be installed on the build machine (Ubuntu: libxcb-cursor0 libxcb-icccm4
# libxcb-util1 libxcb-image0 libxcb-keysyms1 libxcb-render-util0 libxcb-xkb1 libxkbcommon-x11-0 libwayland-egl1).
#   QT_DESKTOP=~/Qt/6.11.1/gcc_64 scripts/build_linux.sh [version-code]
# Result: build/dhaksha-crm_<version>_amd64.deb (Debian, Ubuntu) and build/DhakshaCRM-linux-x64.tar.gz (any
# distribution; unpack and run ./install.sh). The program needs a C library at least as new as the build machine's.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
: "${QT_DESKTOP:?Set QT_DESKTOP to the desktop Qt kit, e.g. ~/Qt/6.11.1/gcc_64}"
VERSION_CODE="${1:-1}"
VERSION="1.0.$VERSION_CODE"
BUILD="${BUILD_DIR:-$ROOT/build/linux}"
OUT="${OUT_DIR:-$ROOT/build}"
cmake -S "$ROOT/app" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$QT_DESKTOP" -DCRM_APP_VERSION_CODE="$VERSION_CODE"
cmake --build "$BUILD" --target dhaksha_crm
PKG="$BUILD/package"
rm -rf "$PKG"; mkdir -p "$PKG" "$OUT"
python3 "$ROOT/scripts/deploy_linux.py" "$BUILD/dhaksha_crm" "$QT_DESKTOP" "$PKG/DhakshaCRM"
strip --strip-unneeded "$PKG/DhakshaCRM/dhaksha_crm"

# 1. tar.gz with an installer for the current user
cp "$ROOT/app/linux/install.sh" "$ROOT/app/linux/dhaksha-crm.desktop" "$ROOT/app/linux/dhaksha-crm.png" "$PKG/DhakshaCRM/"
chmod 755 "$PKG/DhakshaCRM/install.sh" "$PKG/DhakshaCRM/dhaksha_crm"
tar -C "$PKG" --owner=0 --group=0 -czf "$OUT/DhakshaCRM-linux-x64.tar.gz" DhakshaCRM

# 2. .deb for Debian and Ubuntu: /opt/dhaksha-crm, a menu entry and the command dhaksha-crm
DEB="$PKG/deb"
mkdir -p "$DEB/DEBIAN" "$DEB/opt/dhaksha-crm" "$DEB/usr/bin" "$DEB/usr/share/applications" "$DEB/usr/share/icons/hicolor/256x256/apps"
cp -R "$PKG/DhakshaCRM/dhaksha_crm" "$PKG/DhakshaCRM/lib" "$PKG/DhakshaCRM/plugins" "$PKG/DhakshaCRM/qml" "$PKG/DhakshaCRM/qt.conf" "$DEB/opt/dhaksha-crm/"
ln -s /opt/dhaksha-crm/dhaksha_crm "$DEB/usr/bin/dhaksha-crm"
cp "$ROOT/app/linux/dhaksha-crm.png" "$DEB/usr/share/icons/hicolor/256x256/apps/"
sed "s|@EXEC@|/opt/dhaksha-crm/dhaksha_crm|" "$ROOT/app/linux/dhaksha-crm.desktop" > "$DEB/usr/share/applications/dhaksha-crm.desktop"
GLIBC="$(objdump -T "$DEB/opt/dhaksha-crm/dhaksha_crm" | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1 | cut -d_ -f2)"
cat > "$DEB/DEBIAN/control" <<CONTROL
Package: dhaksha-crm
Version: $VERSION
Architecture: amd64
Maintainer: Dhaksha Unmanned Systems
Section: misc
Priority: optional
Installed-Size: $(du -sk "$DEB" | cut -f1)
Depends: libc6 (>= $GLIBC), libstdc++6, libgl1, libegl1, libfontconfig1, libfreetype6, libx11-6, libx11-xcb1, libxcb1, libxcb-glx0, libxcb-randr0, libxcb-render0, libxcb-shape0, libxcb-shm0, libxcb-sync1, libxcb-xfixes0, libxkbcommon0, libdbus-1-3, libglib2.0-0t64 | libglib2.0-0, libwayland-client0, libwayland-cursor0, libwayland-egl1, libssl3t64 | libssl3, zlib1g
Description: Dhaksha CRM application
 Dealer, drone crash, stock, service invoice and payment tracking.
 Connects to the Dhaksha CRM server; the server is installed separately.
CONTROL
find "$DEB" -type d -exec chmod 755 {} +
dpkg-deb --root-owner-group --build "$DEB" "$OUT/dhaksha-crm_${VERSION}_amd64.deb" >/dev/null
ls -la "$OUT/dhaksha-crm_${VERSION}_amd64.deb" "$OUT/DhakshaCRM-linux-x64.tar.gz"
