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
    // One small box per product: its number, its name and its price. The other figures the person may see
    // (before GST, dealer price, margin, cost) show when the box is pressed.
    function details(row) {
        var lines = ["Customer price incl. GST " + Theme.percent(row.gstRate) + ":  " + Theme.money(row.customerPriceInclGst)]
        if (row.customerBasicPrice !== undefined) lines.push("Before GST:  " + Theme.money(row.customerBasicPrice))
        if (row.dealerPrice !== undefined) lines.push("Dealer price:  " + Theme.money(row.dealerPrice))
        if (row.dealerMarginPct !== undefined) lines.push("Dealer margin:  " + Theme.percent(row.dealerMarginPct))
        if (row.procurementCost !== undefined && row.procurementCost !== null) lines.push("Cost:  " + Theme.money(row.procurementCost))
        if (row.hsnCode) lines.push("HSN:  " + row.hsnCode)
        return lines.join("\n")
    }
    function showDetails(row) {
        form.show({ title: (row.materialCode || "") + "  " + (row.description || ""), text: details(row), okText: "Close", noCancel: true, fields: [], onOk: function() {} })
    }
    tile: Item {
        id: box
        required property var modelData
        width: GridView.view.cellWidth
        height: GridView.view.cellHeight
        Rectangle {
            anchors { fill: parent; margins: 4 }
            radius: 10
            color: press.pressed ? Theme.soft : Theme.card
            border.color: Theme.line
            Column {
                anchors { fill: parent; margins: 10 }
                spacing: 2
                Text { text: box.modelData.materialCode || ""; color: Theme.navy; font.pixelSize: 13; font.bold: true; width: parent.width; elide: Text.ElideRight }
                Text {
                    text: box.modelData.description || ""; color: Theme.muted; font.pixelSize: 12
                    width: parent.width; height: 30; wrapMode: Text.Wrap; maximumLineCount: 2; elide: Text.ElideRight
                }
                Text { text: Theme.money(box.modelData.customerPriceInclGst); color: Theme.text; font.pixelSize: 16; font.bold: true; width: parent.width; elide: Text.ElideRight }
                Text { text: "incl. GST " + Theme.percent(box.modelData.gstRate); color: Theme.muted; font.pixelSize: 11 }
            }
            MouseArea { id: press; anchors.fill: parent; onClicked: page.showDetails(box.modelData) }
        }
    }
}
