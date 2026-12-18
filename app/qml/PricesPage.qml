import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The price list in force. The server sends only the prices this user may see:
// customers the customer price, technicians no dealer price, dealers no Dhaksha cost.
ListPage {
    id: page
    title: "Price list"
    searchHint: "Search material code or description"
    emptyText: "No approved price list is in force"
    filter: function(row, text) { return Theme.matches(text, [row.materialCode || "", row.description || "", row.hsnCode || ""]) }
    function load() {
        loading = true
        Api.get("/api/prices", function(ok, data, error, cached) {
            loading = false; failure = ok ? "" : error; fromCache = cached
            if (ok) rows = data.prices
        })
    }
    delegate: Card {
        required property var modelData
        width: ListView.view.width
        spacing: 3
        RowLayout {
            Layout.fillWidth: true
            Text { text: (modelData.materialCode || "") + "  " + (modelData.description || ""); color: Theme.navy; font.pixelSize: 15; font.bold: true; Layout.fillWidth: true; wrapMode: Text.Wrap }
            Text { text: Theme.money(modelData.customerPriceInclGst); color: Theme.text; font.pixelSize: 15; font.bold: true }
        }
        Text {
            text: {
                var parts = ["Customer price incl. GST " + Theme.percent(modelData.gstRate)]
                if (modelData.customerBasicPrice !== undefined) parts.push("before GST " + Theme.money(modelData.customerBasicPrice))
                if (modelData.dealerPrice !== undefined) parts.push("dealer price " + Theme.money(modelData.dealerPrice))
                if (modelData.dealerMarginPct !== undefined) parts.push("margin " + Theme.percent(modelData.dealerMarginPct))
                if (modelData.procurementCost !== undefined && modelData.procurementCost !== null) parts.push("cost " + Theme.money(modelData.procurementCost))
                return parts.join("  ·  ")
            }
            color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.Wrap
        }
    }
}
