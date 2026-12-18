#!/bin/sh
# Installs Dhaksha CRM for the current user (no administrator rights): the program goes to
# ~/.local/opt/dhaksha-crm and an entry is added to the applications menu.
#   ./install.sh [server address]      ./install.sh --remove
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
DEST="$HOME/.local/opt/dhaksha-crm"
MENU="$HOME/.local/share/applications/dhaksha-crm.desktop"
ICON="$HOME/.local/share/icons/hicolor/256x256/apps/dhaksha-crm.png"
if [ "$1" = "--remove" ]; then
    rm -rf "$DEST" "$MENU" "$ICON"
    echo "Dhaksha CRM removed. Its settings and offline copies stay in ~/.config/Dhaksha and ~/.local/share/Dhaksha."
    exit 0
fi
rm -rf "$DEST"
mkdir -p "$DEST" "$(dirname "$MENU")" "$(dirname "$ICON")"
cp -R "$HERE/dhaksha_crm" "$HERE/lib" "$HERE/plugins" "$HERE/qml" "$HERE/qt.conf" "$HERE/install.sh" "$DEST/"
cp "$HERE/dhaksha-crm.png" "$ICON"
sed "s|@EXEC@|\"$DEST/dhaksha_crm\"|" "$HERE/dhaksha-crm.desktop" > "$MENU"
if [ -n "$1" ]; then
    mkdir -p "$HOME/.config/Dhaksha"
    CONF="$HOME/.config/Dhaksha/DhakshaCRM.conf"
    [ -f "$CONF" ] || printf '[General]\nserverUrl=%s\n' "$1" > "$CONF"
fi
echo "Dhaksha CRM installed. Start it from the applications menu, or run $DEST/dhaksha_crm"
