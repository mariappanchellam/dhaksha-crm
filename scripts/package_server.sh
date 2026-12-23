#!/usr/bin/env bash
# Builds the installer of the Dhaksha CRM server for Debian and Ubuntu (x86-64):
# build/dhaksha-crm-server_<version>_amd64.deb. It holds the server with the Qt libraries it needs, the database
# scripts, a systemd service and the command dhaksha-crm-server (see infra/README.md).
# It also holds the browser version of the application, which the server publishes at its own address:
# run scripts/build_web.sh first (or set WEB_DIR to its result).
# First batch (optional): with FIRST_BATCH_DIR set, basic-details.xlsx and price-list.xlsx from that folder go into the
# package and are loaded by "dhaksha-crm-server setup" and by every update, each file once. These are real business
# data: build such a package only for a PRIVATE place, never commit the workbooks, never publish the package.
# Needs: cmake ninja-build g++ patchelf dpkg-deb libpq5 and a desktop Qt kit with the Qt HTTP Server module.
#   QT_DESKTOP=~/Qt/6.11.1/gcc_64 scripts/package_server.sh [version]
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
: "${QT_DESKTOP:?Set QT_DESKTOP to the desktop Qt kit, e.g. ~/Qt/6.11.1/gcc_64}"
QT_DESKTOP="$(realpath "$QT_DESKTOP")"
VERSION="${1:-1.6.2}"
BUILD="${BUILD_DIR:-$ROOT/build/backend}"
OUT="${OUT_DIR:-$ROOT/build}"
WEB="${WEB_DIR:-$ROOT/build/web}"
[ -f "$WEB/dhaksha_crm.wasm.gz" ] || { echo "Browser version not found in $WEB: run scripts/build_web.sh first."; exit 1; }
cmake -S "$ROOT/backend" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$QT_DESKTOP"
cmake --build "$BUILD"

PKG="$BUILD/deb"; APP="$PKG/opt/dhaksha-crm-server"; D="$ROOT/infra/server"
rm -rf "$PKG"
mkdir -p "$PKG/DEBIAN" "$APP/lib" "$APP/plugins/sqldrivers" "$APP/plugins/tls" "$APP/database" "$PKG/usr/bin" "$PKG/lib/systemd/system" "$PKG/etc/default" "$OUT"
cp "$BUILD/dhaksha_crm_server" "$BUILD/crm_keytool" "$APP/"
cp "$QT_DESKTOP/plugins/sqldrivers/libqsqlpsql.so" "$APP/plugins/sqldrivers/"
cp "$QT_DESKTOP/plugins/sqldrivers/libqsqlite.so" "$APP/plugins/sqldrivers/"   # reads a Dhaksha_Inventory database (accounts, part photos)
cp "$QT_DESKTOP/plugins/tls/libqopensslbackend.so" "$APP/plugins/tls/"
# the Qt libraries (and Qt's ICU) that the programs and plug-ins load; everything else comes from the system
for f in "$APP/dhaksha_crm_server" "$APP/crm_keytool" "$APP"/plugins/*/*.so; do
    LD_LIBRARY_PATH="$QT_DESKTOP/lib" ldd "$f" | awk '$2 == "=>" {print $3}'
done | sort -u | while read -r lib; do
    case "$(realpath "$lib")" in "$QT_DESKTOP"/*) cp -L "$lib" "$APP/lib/";; esac
done
patchelf --set-rpath '$ORIGIN/lib' "$APP/dhaksha_crm_server" "$APP/crm_keytool"
strip --strip-unneeded "$APP/dhaksha_crm_server" "$APP/crm_keytool"
printf '[Paths]\nPrefix = .\nPlugins = plugins\n' > "$APP/qt.conf"
mkdir -p "$APP/web" && cp "$WEB"/index.html "$WEB"/*.js "$WEB"/*.gz "$WEB"/*.wasm "$WEB"/*.png "$APP/web/"
cp "$ROOT/database/schema.sql" "$ROOT/database/updates.sql" "$ROOT/database/seed_roles.sql" "$ROOT/database/api_role.sql" "$APP/database/"
if [ -n "${FIRST_BATCH_DIR:-}" ]; then
    mkdir -p "$APP/first-batch"
    for f in basic-details.xlsx price-list.xlsx; do
        [ -f "$FIRST_BATCH_DIR/$f" ] && install -m 640 "$FIRST_BATCH_DIR/$f" "$APP/first-batch/$f"
    done
    ls "$APP/first-batch" | grep -q . || { echo "FIRST_BATCH_DIR holds neither basic-details.xlsx nor price-list.xlsx."; exit 1; }
    echo "This package carries the first batch: $(ls "$APP/first-batch" | tr '\n' ' '). Keep it private."
fi
install -m 755 "$D/dhaksha-crm-server" "$PKG/usr/bin/dhaksha-crm-server"
install -m 644 "$D/dhaksha-crm-server.service" "$PKG/lib/systemd/system/"
install -m 644 "$D/default" "$PKG/etc/default/dhaksha-crm-server"
install -m 755 "$D/postinst" "$D/prerm" "$D/postrm" "$PKG/DEBIAN/"
echo "/etc/default/dhaksha-crm-server" > "$PKG/DEBIAN/conffiles"
GLIBC="$(objdump -T "$APP/dhaksha_crm_server" | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1 | cut -d_ -f2)"
cat > "$PKG/DEBIAN/control" <<CONTROL
Package: dhaksha-crm-server
Version: $VERSION
Architecture: amd64
Maintainer: Dhaksha Unmanned Systems
Section: misc
Priority: optional
Installed-Size: $(du -sk "$PKG" | cut -f1)
Depends: libc6 (>= $GLIBC), libstdc++6, adduser, libpq5, libssl3t64 | libssl3, libgssapi-krb5-2, libglib2.0-0t64 | libglib2.0-0, zlib1g, libzstd1, libbrotli1, postgresql-client | postgresql-client-common
Recommends: postgresql
Description: Dhaksha CRM server
 API server of the Dhaksha dealer CRM, run as a system service.
 Keeps its data in PostgreSQL; "dhaksha-crm-server setup" creates the database.
CONTROL
find "$PKG" -type d -exec chmod 755 {} +
chmod 644 "$APP"/web/*
[ -d "$APP/first-batch" ] && chmod 750 "$APP/first-batch"
dpkg-deb --root-owner-group --build "$PKG" "$OUT/dhaksha-crm-server_${VERSION}_amd64.deb" >/dev/null
ls -la "$OUT/dhaksha-crm-server_${VERSION}_amd64.deb"
