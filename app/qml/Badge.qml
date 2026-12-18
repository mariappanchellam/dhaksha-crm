import QtQuick

// Small coloured status label.
Rectangle {
    id: badge
    property string text
    property color tone: Theme.muted
    implicitWidth: label.implicitWidth + 16
    implicitHeight: label.implicitHeight + 6
    radius: height / 2
    color: Qt.rgba(tone.r, tone.g, tone.b, 0.14)
    visible: text !== ""
    Text { id: label; anchors.centerIn: parent; text: badge.text; color: badge.tone; font.pixelSize: 12; font.bold: true }
}
