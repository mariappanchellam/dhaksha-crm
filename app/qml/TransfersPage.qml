import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Dispatches from Chennai to a dealer's store. The dealer confirms what arrived.
ListPage {
    id: page
    title: "Dispatches"
    searchHint: "Search dispatch number, store, courier"
    emptyText: "No dispatches"
    chips: [{ key: "OPEN", label: "On the way" }, { key: "ALL", label: "All" }]
    filter: function(row, text, chip) {
        if (chip === "OPEN" && row.status !== "DISPATCHED") return false
        return Theme.matches(text, [row.transferNo, row.toWarehouse || "", row.fromWarehouse || "", row.courier || "", row.trackingNo || ""])
    }
    function load() {
        loading = true
        Api.get("/api/transfers", function(ok, data, error, cached) {
            loading = false; failure = ok ? "" : error; fromCache = cached
            if (ok) rows = data.transfers
        })
    }
    function receive(t) {
        var fields = []
        for (var i = 0; i < t.lines.length; ++i)
            fields.push({ key: "q" + t.lines[i].componentId, label: t.lines[i].materialCode + "  " + t.lines[i].description + "  (sent " + Theme.qty(t.lines[i].qty) + ")", type: "number", value: t.lines[i].qty, required: true })
        fields.push({ key: "remarks", label: "Remarks (needed when something is missing)", type: "text" })
        form.show({ title: "Receive " + t.transferNo, text: "Enter what actually arrived.", okText: "Confirm receipt", fields: fields,
            onOk: function(v) {
                var body = { lines: [] }
                if (v.remarks) body.remarks = v.remarks
                for (var k in v) if (k.charAt(0) === "q" && !isNaN(Number(k.substring(1)))) body.lines.push({ componentId: Number(k.substring(1)), qtyReceived: v[k] })
                act("POST", "/api/transfers/" + t.transferId + "/receive", body, null, "Receipt confirmed. The parts are in your stock.")
            } })
    }
    delegate: Card {
        id: row
        required property var modelData
        width: ListView.view.width
        spacing: 4
        RowLayout {
            Layout.fillWidth: true
            Text { text: row.modelData.transferNo; color: Theme.navy; font.pixelSize: 15; font.bold: true; Layout.fillWidth: true }
            Badge { text: row.modelData.status === "DISPATCHED" ? "On the way" : Theme.label(row.modelData.status); tone: Theme.statusColor(row.modelData.status === "DISPATCHED" ? "IN_TRANSIT" : row.modelData.status) }
        }
        Text { text: (row.modelData.fromWarehouse || "") + "  →  " + (row.modelData.toWarehouse || "") + "  ·  " + Theme.fmtDateTime(row.modelData.dispatchedAt); color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.Wrap }
        Text { visible: !!(row.modelData.courier || row.modelData.trackingNo || row.modelData.sapDocumentNo)
               text: [row.modelData.courier, row.modelData.trackingNo, row.modelData.sapDocumentNo ? "SAP " + row.modelData.sapDocumentNo : ""].filter(function(x) { return !!x }).join("  ·  "); color: Theme.muted; font.pixelSize: 12 }
        Repeater {
            model: row.modelData.lines || []
            delegate: RowLayout {
                required property var modelData
                Layout.fillWidth: true
                Text { text: modelData.materialCode + "  " + modelData.description; color: Theme.text; font.pixelSize: 14; Layout.fillWidth: true; wrapMode: Text.Wrap }
                Text { text: "sent " + Theme.qty(modelData.qty) + (row.modelData.status === "RECEIVED" ? "  ·  received " + Theme.qty(modelData.qtyReceived) : ""); color: Theme.text; font.pixelSize: 13 }
            }
        }
        Btn { visible: !page.fromCache && Api.can("inventory.request") && Api.party === "DEALER" && row.modelData.status === "DISPATCHED"; text: "Confirm receipt"; highlighted: true; onClicked: page.receive(row.modelData) }
    }
}
