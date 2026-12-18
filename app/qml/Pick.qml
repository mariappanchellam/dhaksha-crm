import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Choice field. Opens a list with a search box, so it also works for long lists
// (components, drones) on a phone. options: ["A", "B"] or [{value, label, note}].
ColumnLayout {
    id: pick
    property string label
    property var options: []
    property var value: undefined
    property string placeholder: "Choose…"
    readonly property var items: {
        var out = []
        for (var i = 0; i < (options || []).length; ++i) {
            var o = options[i]
            out.push(typeof o === "object" && o !== null ? o : { value: o, label: String(o) })
        }
        return out
    }
    readonly property string currentLabel: {
        for (var i = 0; i < items.length; ++i)
            if (items[i].value === value) return items[i].label
        return ""
    }
    signal picked(var value)
    Layout.fillWidth: true
    spacing: 2

    Text { text: pick.label; color: Theme.muted; font.pixelSize: 12; visible: pick.label !== "" }
    Rectangle {
        Layout.fillWidth: true
        implicitHeight: 48
        radius: 6
        color: "#F0EEE8"
        border.color: tap.pressed ? Theme.primary : "transparent"
        RowLayout {
            anchors.fill: parent; anchors.leftMargin: 12; anchors.rightMargin: 10
            Text {
                Layout.fillWidth: true
                text: pick.currentLabel !== "" ? pick.currentLabel : pick.placeholder
                color: pick.currentLabel !== "" ? Theme.text : Theme.muted
                font.pixelSize: 15; elide: Text.ElideRight
            }
            Text { text: "▾"; color: Theme.muted; font.pixelSize: 15 }
        }
        TapHandler { id: tap; onTapped: { search.text = ""; popup.open() } }
    }

    Popup {
        id: popup
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(parent ? parent.width - 24 : 400, 520)
        height: Math.min(parent ? parent.height - 48 : 500, Math.max(220, list.contentHeight + (search.visible ? 86 : 30)))
        modal: true
        padding: 12
        ColumnLayout {
            anchors.fill: parent
            spacing: 8
            TextField {
                id: search
                visible: pick.items.length > 8
                Layout.fillWidth: true
                placeholderText: "Search"
                selectByMouse: true
            }
            ListView {
                id: list
                Layout.fillWidth: true; Layout.fillHeight: true
                clip: true
                model: {
                    var out = []
                    for (var i = 0; i < pick.items.length; ++i)
                        if (Theme.matches(search.text, [pick.items[i].label, pick.items[i].note || ""])) out.push(pick.items[i])
                    return out
                }
                delegate: ItemDelegate {
                    required property var modelData
                    width: ListView.view.width
                    highlighted: modelData.value === pick.value
                    contentItem: Column {
                        spacing: 1
                        Text { text: modelData.label; color: Theme.text; font.pixelSize: 15; width: parent.width; wrapMode: Text.Wrap }
                        Text { text: modelData.note || ""; visible: text !== ""; color: Theme.muted; font.pixelSize: 12; width: parent.width; wrapMode: Text.Wrap }
                    }
                    onClicked: { pick.value = modelData.value; pick.picked(modelData.value); popup.close() }
                }
                Text { anchors.centerIn: parent; visible: list.count === 0; text: "Nothing found"; color: Theme.muted }
            }
        }
    }
}
