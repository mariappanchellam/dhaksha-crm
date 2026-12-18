import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Stock per store, component and ownership (dealer-owned and consignment are kept apart).
ListPage {
    id: page
    title: "Stock"
    searchHint: "Search material code, description, store"
    emptyText: "No stock"
    chips: [{ key: "ALL", label: "All" }, { key: "LOW", label: "Low stock" }, { key: "TRANSIT", label: "On the way" }]
    property var warehouses: []
    property var components: []
    filter: function(row, text, chip) {
        if (chip === "LOW" && !row.lowStock) return false
        if (chip === "TRANSIT" && !(row.inTransitQty > 0)) return false
        return Theme.matches(text, [row.materialCode, row.description, row.warehouseName])
    }
    function load() {
        loading = true
        Api.get("/api/inventory/balances", function(ok, data, error, cached) {
            loading = false; failure = ok ? "" : error; fromCache = cached
            if (ok) rows = data.balances
        })
    }
    function move() {
        Api.call("GET", "/api/warehouses", null, function(ok, w, error) {
            if (!ok) { Theme.error(error); return }
            Api.call("GET", "/api/components", null, function(ok2, c, error2) {
                if (!ok2) { Theme.error(error2); return }
                form.show({ title: "Stock movement", okText: "Record",
                    fields: [{ key: "type", label: "Kind", type: "pick", required: true, value: "INWARD",
                               options: [{ value: "OPENING", label: "Opening stock" }, { value: "INWARD", label: "Received (inward)" }, { value: "OUTWARD", label: "Issued (outward)" },
                                         { value: "DAMAGE", label: "Damaged" }, { value: "ADJUSTMENT", label: "Count correction (+ or −)" }] },
                             { key: "warehouseId", label: "Store", type: "pick", required: true, options: w.warehouses.map(function(x) { return { value: x.warehouseId, label: x.name, note: x.warehouseCode + (x.dealerName ? "  ·  " + x.dealerName : "") } }) },
                             { key: "componentId", label: "Component", type: "pick", required: true, options: c.components.map(function(x) { return { value: x.componentId, label: x.materialCode + "  " + x.description } }) },
                             { key: "ownership", label: "Ownership (dealer stores only)", type: "pick", options: Theme.options(Api.meta.stockOwnerships) },
                             { key: "qty", label: "Quantity", type: "number", required: true },
                             { key: "remarks", label: "Remarks", type: "text" }],
                    onOk: function(v) { v.clientRef = Api.newUuid(); act("POST", "/api/inventory/transactions", v, null, "Stock movement recorded.") } })
            })
        })
    }
    actions: Btn { visible: Api.can("inventory.adjust"); text: "Movement"; highlighted: true; onClicked: page.move() }
    delegate: Card {
        required property var modelData
        width: ListView.view.width
        spacing: 4
        RowLayout {
            Layout.fillWidth: true
            Text { text: modelData.materialCode + "  " + modelData.description; color: Theme.navy; font.pixelSize: 15; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
            Badge { visible: modelData.lowStock; text: "Low"; tone: Theme.bad }
        }
        Text { text: modelData.warehouseName + (modelData.warehouseOwner === "DEALER" ? "  ·  " + Theme.label(modelData.ownership) : ""); color: Theme.muted; font.pixelSize: 12 }
        RowLayout {
            Layout.fillWidth: true
            spacing: 14
            Repeater {
                model: [{ l: "Free", v: modelData.availableQty, strong: true }, { l: "In store", v: modelData.physicalQty }, { l: "Reserved", v: modelData.reservedQty }, { l: "On the way", v: modelData.inTransitQty }, { l: "Damaged", v: modelData.damagedQty }]
                delegate: Column {
                    required property var modelData
                    visible: modelData.strong === true || modelData.v > 0 || modelData.l === "In store"
                    Text { text: Theme.qty(modelData.v); color: modelData.strong ? Theme.primary : Theme.text; font.pixelSize: 16; font.bold: true }
                    Text { text: modelData.l; color: Theme.muted; font.pixelSize: 11 }
                }
            }
        }
    }
}
