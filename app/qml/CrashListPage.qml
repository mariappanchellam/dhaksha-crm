import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ListPage {
    id: page
    title: "Crashes"
    searchHint: "Search crash number, serial number, customer"
    emptyText: "No crashes"
    chips: [{ key: "OPEN", label: "Open" }, { key: "MINE", label: "Needs action" }, { key: "CLOSED", label: "Closed" }, { key: "ALL", label: "All" }]
    readonly property var done: ["CLOSED", "REJECTED", "DUPLICATE"]
    // The steps where the signed-in user is the one who has to do something.
    function needsMe(s) {
        if (Api.can("crash.assign") && (s === "REPORTED" || s === "ACKNOWLEDGED")) return true
        if (Api.can("crash.approve_repair") && s === "ASSESSMENT_SUBMITTED") return true
        if (Api.can("crash.qc") && s === "QC_PENDING") return true
        if (Api.can("crash.inspect") && (s === "DEALER_ASSIGNED" || s === "FIELD_INSPECTION")) return true
        if (Api.can("crash.update_repair") && ["REPAIR_APPROVED", "PARTS_REQUESTED", "PARTS_AVAILABLE", "REPAIR_IN_PROGRESS", "REPAIR_COMPLETED", "CUSTOMER_HANDOVER"].indexOf(s) >= 0) return true
        return false
    }
    filter: function(row, text, chip) {
        var closed = done.indexOf(row.status) >= 0
        if (chip === "OPEN" && closed) return false
        if (chip === "CLOSED" && !closed) return false
        if (chip === "MINE" && !needsMe(row.status)) return false
        return Theme.matches(text, [row.crashNo, row.serialNo, row.uin || "", row.customerName || "", row.dealerName || "", row.district || "", row.legacyTicketNo || ""])
    }
    function load() {
        loading = true
        Api.get("/api/crashes", function(ok, data, error, cached) {
            loading = false; failure = ok ? "" : error; fromCache = cached
            if (ok) rows = data.crashes
        })
    }
    actions: Btn { visible: Api.can("crash.report"); text: "Report"; highlighted: true; onClicked: Theme.open("ReportCrashPage", {}) }
    delegate: Card {
        required property var modelData
        width: ListView.view.width
        spacing: 4
        RowLayout {
            Layout.fillWidth: true
            Text { text: modelData.crashNo; color: Theme.navy; font.pixelSize: 15; font.bold: true; Layout.fillWidth: true }
            Badge { text: Theme.label(modelData.status); tone: Theme.statusColor(modelData.status) }
        }
        Text { text: modelData.serialNo + (modelData.modelCode ? "  ·  " + modelData.modelCode : "") + "  ·  " + (modelData.customerName || ""); color: Theme.text; font.pixelSize: 14; Layout.fillWidth: true; elide: Text.ElideRight }
        Text {
            text: Theme.fmtDateTime(modelData.crashAt) + (modelData.district ? "  ·  " + modelData.district : "") + (modelData.dealerName ? "  ·  " + modelData.dealerName : "")
            color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; elide: Text.ElideRight
        }
        TapHandler { onTapped: Theme.open("CrashPage", { crashId: modelData.crashId }) }
    }
}
