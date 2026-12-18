import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Text field with a label above it.
ColumnLayout {
    id: field
    property string label
    property alias text: input.text
    property string placeholderText        // shown only while the field is empty and not being typed in
    property alias echoMode: input.echoMode
    property alias inputMethodHints: input.inputMethodHints
    property alias readOnly: input.readOnly
    property alias input: input
    signal accepted()
    Layout.fillWidth: true
    spacing: 2
    Text { text: field.label; color: Theme.muted; font.pixelSize: 12; visible: field.label !== "" }
    TextField {
        id: input
        Layout.fillWidth: true
        selectByMouse: true
        placeholderText: text === "" && !activeFocus ? field.placeholderText : ""
        onAccepted: field.accepted()
    }
}
