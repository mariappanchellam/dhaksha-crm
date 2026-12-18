import QtQuick
import QtQuick.Controls

// The app's button: filled when highlighted, outlined otherwise, text only when flat.
// Drawn with plain rectangles so that it looks the same on every phone and PC.
Button {
    id: control
    property color tone: Theme.primary
    implicitHeight: 46
    leftPadding: flat ? 10 : 18
    rightPadding: flat ? 10 : 18
    font.pixelSize: 14
    font.bold: true
    contentItem: Text {
        text: control.text
        font: control.font
        color: !control.enabled ? "#9AA39E" : control.highlighted ? "white" : control.tone
        horizontalAlignment: Text.AlignHCenter
        verticalAlignment: Text.AlignVCenter
        elide: Text.ElideRight
    }
    background: Rectangle {
        implicitWidth: 64
        radius: 8
        color: !control.enabled ? "#E6E3DB"
             : control.highlighted ? (control.down ? Qt.darker(control.tone, 1.25) : control.tone)
             : control.down ? Theme.soft : control.flat ? "transparent" : Theme.card
        border.width: control.flat || control.highlighted || !control.enabled ? 0 : 1
        border.color: control.tone
    }
}
