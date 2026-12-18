import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// A short list of "component × quantity" lines with add and remove.
// lines: [{ componentId, label, qty, action }]
ColumnLayout {
    id: editor
    property var components: []        // options for the picker: [{ value, label, note }]
    property var lines: []
    property var actions: []           // optional: e.g. ["REPLACE", "REPAIR"]
    property bool readOnly: false
    Layout.fillWidth: true
    spacing: 6
    function labelOf(id) { for (var i = 0; i < components.length; ++i) if (components[i].value === id) return components[i].label; return "Component " + id }
    function add() {
        var q = Number(qty.text)
        if (pick.value === undefined || !(q > 0)) { Theme.error("Choose a component and a quantity above zero."); return }
        var out = lines.slice()
        out.push({ componentId: pick.value, label: labelOf(pick.value), qty: q, action: actionPick.visible ? actionPick.value : undefined })
        lines = out
        pick.value = undefined; qty.text = "1"
    }
    Repeater {
        model: editor.lines
        delegate: RowLayout {
            required property var modelData
            required property int index
            Layout.fillWidth: true
            Text { text: modelData.label || editor.labelOf(modelData.componentId); color: Theme.text; font.pixelSize: 14; Layout.fillWidth: true; wrapMode: Text.Wrap }
            Badge { visible: !!modelData.action; text: Theme.label(modelData.action || ""); tone: Theme.primary }
            Text { text: "× " + Theme.qty(modelData.qty); color: Theme.text; font.pixelSize: 14; font.bold: true }
            ToolButton { visible: !editor.readOnly; text: "✕"; onClicked: { var out = editor.lines.slice(); out.splice(index, 1); editor.lines = out } }
        }
    }
    Text { visible: editor.lines.length === 0; text: "No parts listed yet"; color: Theme.muted; font.pixelSize: 13 }
    Pick { id: pick; visible: !editor.readOnly; label: "Component"; options: editor.components; placeholder: "Choose a component" }
    RowLayout {
        visible: !editor.readOnly
        Layout.fillWidth: true
        spacing: 10
        Pick { id: actionPick; visible: editor.actions.length > 0; label: "What is needed"; options: Theme.options(editor.actions); value: editor.actions.length ? editor.actions[0] : undefined }
        Field { id: qty; label: "Quantity"; text: "1"; inputMethodHints: Qt.ImhFormattedNumbersOnly; Layout.maximumWidth: 110 }
        Btn { text: "Add"; Layout.alignment: Qt.AlignBottom; onClicked: editor.add() }
    }
}
