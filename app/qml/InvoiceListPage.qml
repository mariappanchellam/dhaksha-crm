import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Invoices with the day count of the 15-day target and its colour.
ListPage {
    id: page
    title: "Invoices"
    searchHint: "Search invoice number, dealer, crash"
    emptyText: "No invoices"
    property string band                      // opened from the dashboard for one colour
    chips: [{ key: "OPEN", label: "Open" }, { key: "MINE", label: "Needs action" }, { key: "PAID", label: "Paid" }, { key: "ALL", label: "All" }]
    function needsMe(s) {
        if (Api.can("invoice.prepare") && (s === "DRAFT" || s === "CLARIFICATION_REQUIRED")) return true
        if (Api.can("invoice.verify") && (s === "SUBMITTED" || s === "VERIFICATION_PENDING")) return true
        if (Api.can("invoice.approve") && s === "VERIFICATION_PENDING") return true
        if (Api.can("payment.record") && (s === "APPROVED" || s === "PAYMENT_PROCESSING" || s === "PARTIALLY_PAID")) return true
        return false
    }
    filter: function(row, text, chip) {
        var closed = row.status === "FULLY_PAID" || row.status === "REJECTED"
        if (chip === "OPEN" && closed) return false
        if (chip === "PAID" && row.status !== "FULLY_PAID") return false
        if (chip === "MINE" && !needsMe(row.status)) return false
        if (band !== "" && (row.slaBand !== band || closed)) return false
        return Theme.matches(text, [row.invoiceNo, row.dealerName || "", row.crashNo || "", row.sapVendorCode || ""])
    }
    function load() {
        loading = true
        Api.get("/api/invoices", function(ok, data, error, cached) {
            loading = false; failure = ok ? "" : error; fromCache = cached
            if (ok) rows = data.invoices
        })
    }
    actions: Btn { visible: page.band !== ""; text: Theme.label(page.band) + " only ✕"; onClicked: page.band = "" }
    delegate: Card {
        required property var modelData
        width: ListView.view.width
        spacing: 4
        RowLayout {
            Layout.fillWidth: true
            Text { text: modelData.invoiceNo; color: Theme.navy; font.pixelSize: 15; font.bold: true; Layout.fillWidth: true }
            Badge { visible: !!modelData.firstSubmittedAt && modelData.status !== "FULLY_PAID" && modelData.status !== "REJECTED"; text: "Day " + modelData.ageDays; tone: Theme.bandColor(modelData.slaBand) }
            Badge { text: Theme.label(modelData.status); tone: Theme.statusColor(modelData.status) }
        }
        Text { text: (modelData.dealerName || "") + "  ·  " + (modelData.crashNo || "") + "  ·  billed to " + Theme.label(modelData.billTo); color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true; elide: Text.ElideRight }
        Text {
            visible: modelData.approved > 0
            text: "Approved " + Theme.money(modelData.approved) + "  ·  paid " + Theme.money(modelData.paid) + "  ·  open " + Theme.money(modelData.outstanding)
            color: Theme.muted; font.pixelSize: 12
        }
        TapHandler { onTapped: Theme.open("InvoicePage", { invoiceId: modelData.invoiceId }) }
    }
}
