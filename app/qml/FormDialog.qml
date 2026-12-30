import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// One dialog for every small form and confirmation in the app.
//   dialog.show({ title, text, okText, danger,
//                 fields: [{ key, label, type: "text" | "area" | "number" | "pick" | "check" | "multi" | "date" | "info",
//                            options, value, required, hint }],
//                 onOk: function(values) { ... } })
// Numbers are returned as numbers, empty fields are left out.
Dialog {
    id: dialog
    property var spec: ({})
    property var values: ({})
    property string problem
    parent: Overlay.overlay
    anchors.centerIn: parent
    width: Math.min(parent ? parent.width - 24 : 420, 520)
    height: Math.min(parent ? parent.height - 32 : 600, implicitHeight)
    modal: true
    title: spec.title || ""
    closePolicy: Popup.CloseOnEscape

    function show(s) {
        var v = {}
        var f = s.fields || []
        for (var i = 0; i < f.length; ++i)
            if (f[i].value !== undefined && f[i].value !== null) v[f[i].key] = f[i].value
        values = v
        problem = ""
        spec = s
        open()
    }
    function set(key, value) { var v = values; v[key] = value; values = v }
    function finish() {
        var f = spec.fields || []
        var out = {}
        for (var i = 0; i < f.length; ++i) {
            if (f[i].type === "info") continue
            var v = values[f[i].key]
            if (typeof v === "string") v = v.trim()
            var empty = v === undefined || v === null || v === "" || (f[i].type === "multi" && v.length === 0)
            if (empty && f[i].required) { problem = "Please fill in: " + f[i].label; return }
            if (empty) continue
            if (f[i].type === "number") {
                v = Number(String(v).replace(/,/g, ""))
                if (isNaN(v)) { problem = f[i].label + " must be a number"; return }
            }
            if (f[i].type === "date" && !/^\d{4}-\d{2}-\d{2}$/.test(v)) { problem = f[i].label + ": write the date as YYYY-MM-DD"; return }
            out[f[i].key] = v
        }
        close()
        if (spec.onOk) spec.onOk(out)
    }

    contentItem: Flickable {
        clip: true
        implicitHeight: form.implicitHeight
        contentHeight: form.implicitHeight
        ScrollBar.vertical: ScrollBar {}
        ColumnLayout {
            id: form
            width: parent.width
            spacing: 10
            Text {
                visible: !!dialog.spec.text
                text: dialog.spec.text || ""
                color: Theme.text; font.pixelSize: 14; lineHeight: 1.2
                Layout.fillWidth: true; wrapMode: Text.Wrap
            }
            Repeater {
                model: dialog.spec.fields || []
                delegate: ColumnLayout {
                    id: row
                    required property var modelData
                    readonly property string kind: modelData.type || "text"
                    Layout.fillWidth: true
                    spacing: 2
                    Text {
                        visible: row.kind !== "check"
                        text: row.modelData.label + (row.modelData.required ? " *" : "")
                        color: row.kind === "info" ? Theme.text : Theme.muted
                        font.pixelSize: row.kind === "info" ? 14 : 12
                        Layout.fillWidth: true; wrapMode: Text.Wrap
                    }
                    TextField {
                        visible: row.kind === "text" || row.kind === "number" || row.kind === "date"
                        Layout.fillWidth: true
                        selectByMouse: true
                        text: row.modelData.value !== undefined && row.modelData.value !== null ? String(row.modelData.value) : ""
                        placeholderText: text === "" && !activeFocus ? (row.kind === "date" ? "YYYY-MM-DD" : (row.modelData.hint || "")) : ""
                        inputMethodHints: row.kind === "number" ? Qt.ImhFormattedNumbersOnly : Qt.ImhNone
                        onTextEdited: dialog.set(row.modelData.key, text)
                    }
                    TextArea {
                        visible: row.kind === "area"
                        Layout.fillWidth: true
                        Layout.minimumHeight: 84
                        wrapMode: TextEdit.Wrap
                        selectByMouse: true
                        text: row.modelData.value || ""
                        placeholderText: row.modelData.hint || ""
                        onTextChanged: if (visible) dialog.set(row.modelData.key, text)
                    }
                    Pick {
                        visible: row.kind === "pick"
                        options: row.kind === "pick" ? (row.modelData.options || []) : []
                        value: row.modelData.value
                        onPicked: v => dialog.set(row.modelData.key, v)
                    }
                    CheckBox {
                        visible: row.kind === "check"
                        text: row.modelData.label
                        checked: !!row.modelData.value
                        onToggled: dialog.set(row.modelData.key, checked)
                    }
                    Repeater {
                        model: row.kind === "multi" ? (row.modelData.options || []) : []
                        delegate: CheckBox {
                            required property var modelData
                            readonly property var code: typeof modelData === "object" ? modelData.value : modelData
                            text: typeof modelData === "object" ? modelData.label : modelData
                            checked: (row.modelData.value || []).indexOf(code) >= 0
                            onToggled: {
                                var list = (dialog.values[row.modelData.key] || []).slice()
                                var at = list.indexOf(code)
                                if (checked && at < 0) list.push(code)
                                if (!checked && at >= 0) list.splice(at, 1)
                                dialog.set(row.modelData.key, list)
                            }
                        }
                    }
                    Text {
                        visible: !!row.modelData.hint && row.kind !== "text" && row.kind !== "number" && row.kind !== "area"
                        text: row.modelData.hint || ""
                        color: Theme.muted; font.pixelSize: 12
                        Layout.fillWidth: true; wrapMode: Text.Wrap
                    }
                }
            }
            Text {
                visible: dialog.problem !== ""
                text: dialog.problem
                color: Theme.bad; font.pixelSize: 13
                Layout.fillWidth: true; wrapMode: Text.Wrap
            }
        }
    }

    footer: DialogButtonBox {
        Btn { text: "Cancel"; flat: true; visible: !dialog.spec.noCancel; DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
        Btn {
            objectName: "formOk"
            text: dialog.spec.okText || "OK"
            flat: true
            tone: dialog.spec.danger ? Theme.bad : Theme.primary
            onClicked: dialog.finish()
        }
        onRejected: dialog.close()
    }
}
