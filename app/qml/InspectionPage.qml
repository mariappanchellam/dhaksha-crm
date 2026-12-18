import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Field inspection of a crashed drone. "Save" keeps a draft on the server;
// "Send the assessment" hands it to Chennai. Without a connection it waits on the device.
PageBase {
    id: page
    property int crashId: 0
    property string crashNo
    property var components: []
    property string clientRef: Api.newUuid()
    title: "Inspection " + crashNo
    function load() {
        Api.get("/api/components", function(ok, data) {
            if (!ok) return
            var out = []
            for (var i = 0; i < data.components.length; ++i)
                out.push({ value: data.components[i].componentId, label: data.components[i].materialCode + "  " + data.components[i].description })
            components = out
        })
        Api.get("/api/crashes/" + crashId, function(ok, data) {
            if (!ok || !data.crash.inspections || data.crash.inspections.length === 0) return
            var last = data.crash.inspections[data.crash.inspections.length - 1]
            if (last.submittedAt) return
            findings.text = last.findings || ""; condition.text = last.droneCondition || ""; remarks.text = last.remarks || ""
            var lines = []
            for (var i = 0; i < last.items.length; ++i)
                lines.push({ componentId: last.items[i].componentId, label: last.items[i].materialCode + "  " + last.items[i].description, qty: last.items[i].qty, action: last.items[i].action })
            items.lines = lines
        })
    }
    function save(submit) {
        if (submit && findings.text.trim() === "") { Theme.error("Write what you found before sending the assessment."); return }
        var lines = []
        for (var i = 0; i < items.lines.length; ++i)
            lines.push({ componentId: items.lines[i].componentId, action: items.lines[i].action || "REPLACE", qty: items.lines[i].qty })
        var body = { findings: findings.text.trim(), items: lines, submit: submit, clientRef: clientRef }
        if (condition.text.trim() !== "") body.droneCondition = condition.text.trim()
        if (remarks.text.trim() !== "") body.remarks = remarks.text.trim()
        if (basis.value) body.warrantyBasis = basis.value
        if (category.value) body.repairCategory = category.value
        loading = true
        Api.postOrQueue("/api/crashes/" + crashId + "/inspection", body, "Inspection of " + crashNo, function(ok, data, error, queued) {
            loading = false
            if (!ok) { Theme.error(error); return }
            clientRef = Api.newUuid()
            Theme.notify(queued ? "No connection. The inspection is saved on this device and will be sent automatically." : submit ? "Assessment sent to Chennai." : "Inspection saved.")
            var view = page.StackView.view
            if ((submit || queued) && view && view.depth > 1) { view.pop(); if (view.currentItem && view.currentItem.load) view.currentItem.load() }
        })
    }
    Card {
        title: "What did you find?"
        ColumnLayout {
            Layout.fillWidth: true; spacing: 2
            Text { text: "Findings"; color: Theme.muted; font.pixelSize: 12 }
            TextArea { id: findings; objectName: "findings"; Layout.fillWidth: true; Layout.minimumHeight: 96; wrapMode: TextEdit.Wrap; selectByMouse: true }
        }
        Field { id: condition; label: "Condition of the drone" }
        Field { id: remarks; label: "Remarks" }
    }
    Card {
        title: "Parts to replace or repair"
        LinesEditor { id: items; components: page.components; actions: ["REPLACE", "REPAIR", "NO_ACTION"] }
    }
    Card {
        title: "Classification (optional)"
        Text { text: "Leave the warranty empty to let the system decide from the drone's sale date."; color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.Wrap }
        Pick { id: basis; label: "Warranty"; options: Theme.options(Api.meta.warrantyBases); placeholder: "Decide from the drone's dates" }
        Pick { id: category; label: "Repair category"; options: Api.meta.repairCategories || []; placeholder: "Not set" }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 10
        Btn { Layout.fillWidth: true; implicitHeight: 52; text: "Save"; onClicked: page.save(false) }
        Btn { objectName: "sendAssessment"; Layout.fillWidth: true; implicitHeight: 52; highlighted: true; text: "Send the assessment"; onClicked: page.save(true) }
    }
}
