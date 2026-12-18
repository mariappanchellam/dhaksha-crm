import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Report a crash. Works without a connection: the report waits on the device and
// is sent when the server can be reached again (the reference makes a repeat harmless).
PageBase {
    id: page
    title: "Report a crash"
    property var drones: []
    property string clientRef: Api.newUuid()
    function load() {
        Api.get("/api/drones", function(ok, data) {
            if (!ok) return
            var out = []
            for (var i = 0; i < data.drones.length; ++i) {
                var d = data.drones[i]
                out.push({ value: d.serialNo, label: d.serialNo + (d.uin ? "  ·  " + d.uin : ""), note: (d.modelName || d.modelCode || "") + "  ·  " + (d.customerName || "") + "  ·  " + (d.warrantyStatus || "") })
            }
            drones = out
        })
    }
    function submit() {
        var serial = drone.value || serialTyped.text.trim()
        if (!serial) { Theme.error("Choose the drone or type its serial number or UIN."); return }
        if (!/^\d{4}-\d{2}-\d{2}$/.test(dateField.text.trim()) || !/^\d{1,2}:\d{2}$/.test(timeField.text.trim())) { Theme.error("Write the date as YYYY-MM-DD and the time as HH:MM."); return }
        if (description.text.trim() === "") { Theme.error("Describe what happened."); return }
        var t = timeField.text.trim(); if (t.length === 4) t = "0" + t
        var body = { serialNo: serial, uin: serial, crashAt: dateField.text.trim() + "T" + t + ":00" + Api.nowIso().slice(-6), description: description.text.trim(), clientRef: clientRef }
        var extra = { locality: locality.text, district: district.text, state: stateField.text, pilotName: pilotName.text, pilotMobile: pilotMobile.text }
        for (var k in extra) if (extra[k].trim() !== "") body[k] = extra[k].trim()
        loading = true
        Api.postOrQueue("/api/crashes", body, "Crash report for " + serial, function(ok, data, error, queued) {
            loading = false
            if (!ok) { Theme.error(error); return }
            clientRef = Api.newUuid()
            description.text = ""
            Theme.changed("crashes")
            if (queued) { Theme.notify("No connection. The report is saved on this device and will be sent automatically."); return }
            Theme.notify("Crash " + data.crash.crashNo + " reported.")
            var view = page.StackView.view
            if (view && view.depth > 1) view.pop()
            Theme.open("CrashPage", { crashId: data.crash.crashId })
        })
    }
    Card {
        title: "Which drone?"
        Pick { id: drone; visible: page.drones.length > 0; label: "Drone"; options: page.drones; placeholder: "Choose the drone" }
        Field { id: serialTyped; visible: drone.value === undefined; label: page.drones.length > 0 ? "…or type the serial number or UIN" : "Serial number or UIN"; inputMethodHints: Qt.ImhNoPredictiveText }
    }
    Card {
        title: "What happened?"
        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Field { id: dateField; label: "Date of the crash"; text: Api.today(); placeholderText: "YYYY-MM-DD" }
            Field { id: timeField; label: "Time"; text: Api.nowIso().substring(11, 16); placeholderText: "HH:MM" }
        }
        ColumnLayout {
            Layout.fillWidth: true
            spacing: 2
            Text { text: "Description"; color: Theme.muted; font.pixelSize: 12 }
            TextArea { id: description; objectName: "crashDescription"; Layout.fillWidth: true; Layout.minimumHeight: 96; wrapMode: TextEdit.Wrap; selectByMouse: true; placeholderText: "What happened, and what is damaged?" }
        }
    }
    Card {
        title: "Where, and who was flying? (optional)"
        Field { id: locality; label: "Village / place" }
        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Field { id: district; label: "District" }
            Field { id: stateField; label: "State" }
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Field { id: pilotName; label: "Pilot name" }
            Field { id: pilotMobile; label: "Pilot mobile"; inputMethodHints: Qt.ImhDialableCharactersOnly }
        }
    }
    Btn { objectName: "reportButton"; Layout.fillWidth: true; implicitHeight: 54; highlighted: true; text: "Report the crash"; onClicked: page.submit() }
}
