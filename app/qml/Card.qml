import QtQuick
import QtQuick.Layouts

// White rounded panel with an optional title; children are laid out in a column.
Rectangle {
    id: card
    property string title
    property alias spacing: column.spacing
    default property alias content: column.data
    Layout.fillWidth: true
    implicitHeight: column.implicitHeight + 28
    radius: 12
    color: Theme.card
    border.color: Theme.line
    ColumnLayout {
        id: column
        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 14 }
        spacing: 8
        Text {
            visible: card.title !== ""
            text: card.title
            color: Theme.navy; font.pixelSize: 15; font.bold: true
            Layout.fillWidth: true; wrapMode: Text.Wrap
        }
    }
}
