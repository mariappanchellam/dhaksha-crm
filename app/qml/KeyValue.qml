import QtQuick
import QtQuick.Layouts

// "Label    value" line; hidden while the value is empty.
RowLayout {
    property string label
    property string value
    property bool strong: false
    visible: value !== ""
    Layout.fillWidth: true
    spacing: 10
    Text { text: parent.label; color: Theme.muted; font.pixelSize: 13; Layout.preferredWidth: 124; Layout.alignment: Qt.AlignTop; wrapMode: Text.Wrap }
    Text { text: parent.value; color: Theme.text; font.pixelSize: 14; font.bold: parent.strong; Layout.fillWidth: true; wrapMode: Text.Wrap }
}
