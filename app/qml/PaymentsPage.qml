import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ListPage {
    id: page
    title: "Payments"
    searchHint: "Search payment number, invoice, UTR"
    emptyText: "No payments"
    filter: function(row, text) { return Theme.matches(text, [row.paymentNo || "", row.invoiceNo || "", row.utr || "", row.dealerName || "", row.farmsRef || "", row.poNo || ""]) }
    function load() {
        loading = true
        Api.get("/api/payments", function(ok, data, error, cached) {
            loading = false; failure = ok ? "" : error; fromCache = cached
            if (ok) rows = data.payments
        })
    }
    delegate: Card {
        required property var modelData
        width: ListView.view.width
        spacing: 3
        RowLayout {
            Layout.fillWidth: true
            Text { text: (modelData.paymentNo || "") + "  ·  " + Theme.label(modelData.category); color: Theme.navy; font.pixelSize: 15; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
            Badge { visible: modelData.kind !== "PAYMENT"; text: Theme.label(modelData.kind); tone: Theme.bad }
            Text { text: Theme.money(modelData.amount); color: modelData.amount < 0 ? Theme.bad : Theme.text; font.pixelSize: 15; font.bold: true }
        }
        Text { text: [modelData.invoiceNo, modelData.dealerName, Theme.fmtDate(modelData.paidOn)].filter(function(x) { return !!x }).join("  ·  "); color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true; elide: Text.ElideRight }
        Text { text: [modelData.utr ? "UTR " + modelData.utr : "", modelData.farmsRef ? "FARMS " + modelData.farmsRef : "", modelData.poNo ? "PO " + modelData.poNo : "", modelData.remarks].filter(function(x) { return !!x }).join("  ·  "); visible: text !== ""; color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.Wrap }
        TapHandler { onTapped: if (modelData.invoiceId) Theme.open("InvoicePage", { invoiceId: modelData.invoiceId }) }
    }
}
