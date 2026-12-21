import QtQuick
import QtQuick.Layouts

// One key figure of the dashboard: a number that counts up, a title and a short hint.
Rectangle {
    id: root
    property string title
    property real value: 0
    property string hint: ""
    property int decimals: 0
    property bool money: false
    property color tint: Theme.primary
    property bool clickable: false
    signal clicked()

    property real shown: 0
    onValueChanged: shown = value
    Component.onCompleted: shown = value
    Behavior on shown { NumberAnimation { duration: 800; easing.type: Easing.OutCubic } }

    Layout.fillWidth: true
    implicitHeight: 96
    radius: 12
    color: Theme.card
    border.color: Theme.line
    scale: clickable && tap.pressed ? 0.97 : 1
    Behavior on scale { NumberAnimation { duration: 120 } }

    Rectangle { x: 12; y: 14; width: 4; height: 30; radius: 2; color: root.tint }
    Column {
        anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 24; rightMargin: 10; topMargin: 10 }
        spacing: 1
        Text { width: parent.width; text: root.title; color: Theme.muted; font.pixelSize: 12; elide: Text.ElideRight }
        Text {
            width: parent.width
            text: root.money ? Theme.money(Math.round(root.shown)) : Number(root.shown.toFixed(root.decimals)).toLocaleString(Qt.locale("en_IN"), "f", root.decimals)
            color: Theme.text; font.pixelSize: root.money ? 20 : 28; font.bold: true; elide: Text.ElideRight
        }
        Text { width: parent.width; text: root.hint; color: root.tint; font.pixelSize: 11; elide: Text.ElideRight }
    }
    TapHandler { id: tap; enabled: root.clickable; onTapped: root.clicked() }
    HoverHandler { enabled: root.clickable; cursorShape: Qt.PointingHandCursor }
}
