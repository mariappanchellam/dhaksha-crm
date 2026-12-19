import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The first screen: the materials with their prices (what this person may see of them), and for
// Chennai and dealer roles with reports the crashes by status, open invoices by SLA colour and money pending.
PageBase {
    id: page
    title: "Dashboard"
    property var board: ({})
    readonly property bool reports: Api.can("report.view")
    readonly property bool prices: Api.can("price.view_customer") || Api.can("price.view_dealer")
    property var materials: []
    property var stock: ({})          // material code -> free quantity, where this person may see stock
    readonly property var shownMaterials: {
        var out = []
        for (var i = 0; i < materials.length; ++i)
            if (Theme.matches(materialSearch.text, [materials[i].materialCode || "", materials[i].description || "", materials[i].hsnCode || ""])) out.push(materials[i])
        return out
    }
    function load() {
        if (reports) {
            loading = true
            Api.get("/api/dashboard", function(ok, d, error, cached) {
                loading = false; failure = ok ? "" : error; fromCache = cached
                if (ok) board = d
            })
        }
        if (prices)
            Api.get("/api/prices", function(ok, d) { if (ok) materials = d.prices })
        if (Api.can("inventory.view_own") || Api.can("inventory.view_all"))
            Api.get("/api/inventory/balances", function(ok, d) {
                if (!ok) return
                var free = {}
                for (var i = 0; i < (d.balances || []).length; ++i) {
                    var b = d.balances[i]
                    free[b.materialCode] = (free[b.materialCode] || 0) + (Number(b.availableQty) || 0)
                }
                stock = free
            })
    }
    component Bar: RowLayout {
        property string name
        property real value
        property real max
        property color tone: Theme.primary
        property string shownValue: String(value)
        Layout.fillWidth: true
        spacing: 8
        Text { text: parent.name; color: Theme.text; font.pixelSize: 13; Layout.preferredWidth: 150; elide: Text.ElideRight }
        Rectangle {
            Layout.fillWidth: true; implicitHeight: 14; radius: 7; color: "#EEEAE0"
            Rectangle { width: parent.width * (parent.parent.max > 0 ? Math.min(1, parent.parent.value / parent.parent.max) : 0); height: parent.height; radius: 7; color: parent.parent.tone }
        }
        Text { text: parent.shownValue; color: Theme.text; font.pixelSize: 13; font.bold: true; Layout.preferredWidth: 90; horizontalAlignment: Text.AlignRight }
    }
    function maxOf(list, key) { var m = 0; for (var i = 0; i < (list || []).length; ++i) m = Math.max(m, Number(list[i][key]) || 0); return m }

    Card {
        visible: page.prices
        title: "Materials and prices"
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            TextField { id: materialSearch; objectName: "materialSearch"; Layout.fillWidth: true; placeholderText: "Search material code or description"; selectByMouse: true }
            Btn { text: "Export"; flat: true; implicitHeight: 40; enabled: page.shownMaterials.length > 0; onClicked: Theme.notify(Api.exportRows("materials and prices", page.shownMaterials)) }
        }
        Text {
            visible: page.materials.length === 0
            text: Api.can("master.manage") ? "No price list is in force yet. Add the materials and approve a price list under Masters."
                                           : "No price list is in force yet."
            color: Theme.muted; font.pixelSize: 14; Layout.fillWidth: true; wrapMode: Text.Wrap
        }
        Text {
            visible: page.materials.length > 0
            text: page.shownMaterials.length + " of " + page.materials.length + " materials"
            color: Theme.muted; font.pixelSize: 12
        }
        ListView {
            id: materialList
            objectName: "materialList"
            visible: page.materials.length > 0
            Layout.fillWidth: true
            implicitHeight: Math.min(contentHeight, 380)
            clip: true
            model: page.shownMaterials
            ScrollBar.vertical: ScrollBar { policy: materialList.contentHeight > materialList.height ? ScrollBar.AlwaysOn : ScrollBar.AsNeeded }
            delegate: Rectangle {
                required property var modelData
                required property int index
                width: ListView.view.width
                height: line.implicitHeight + 14
                color: index % 2 ? "#FAF8F3" : "white"
                RowLayout {
                    id: line
                    anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; leftMargin: 8; rightMargin: 22 }
                    spacing: 10
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 1
                        Text { text: (modelData.materialCode || "") + "  " + (modelData.description || ""); color: Theme.navy; font.pixelSize: 14; font.bold: true; Layout.fillWidth: true; wrapMode: Text.Wrap }
                        Text {
                            text: {
                                var parts = ["GST " + Theme.percent(modelData.gstRate)]
                                if (modelData.dealerPrice !== undefined) parts.push("dealer price " + Theme.money(modelData.dealerPrice))
                                if (modelData.dealerMarginPct !== undefined) parts.push("margin " + Theme.percent(modelData.dealerMarginPct))
                                if (page.stock[modelData.materialCode] !== undefined) parts.push("free stock " + page.stock[modelData.materialCode])
                                return parts.join("  ·  ")
                            }
                            color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.Wrap
                        }
                    }
                    ColumnLayout {
                        spacing: 0
                        Text { text: Theme.money(modelData.customerPriceInclGst); color: Theme.text; font.pixelSize: 15; font.bold: true; Layout.alignment: Qt.AlignRight }
                        Text { text: "customer price"; color: Theme.muted; font.pixelSize: 11; Layout.alignment: Qt.AlignRight }
                    }
                }
            }
        }
    }
    Card {
        visible: page.reports
        title: "Open invoices by day count (15-day target)"
        RowLayout {
            Layout.fillWidth: true
            spacing: 8
            Repeater {
                model: ["GREEN", "GREEN_MONITOR", "YELLOW", "YELLOW_URGENT", "RED"]
                delegate: Rectangle {
                    required property string modelData
                    Layout.fillWidth: true
                    implicitHeight: 64; radius: 10
                    color: Qt.rgba(Theme.bandColor(modelData).r, Theme.bandColor(modelData).g, Theme.bandColor(modelData).b, 0.13)
                    Column {
                        anchors.centerIn: parent
                        Text { anchors.horizontalCenter: parent.horizontalCenter; text: String((page.board.openInvoicesByBand || {})[modelData] || 0); color: Theme.bandColor(modelData); font.pixelSize: 22; font.bold: true }
                        Text { anchors.horizontalCenter: parent.horizontalCenter; text: Theme.label(modelData); color: Theme.muted; font.pixelSize: 11 }
                    }
                    TapHandler { onTapped: Theme.open("InvoiceListPage", { band: modelData }) }
                }
            }
        }
    }
    Card {
        visible: page.reports
        title: "Crashes by status"
        Text { visible: (page.board.crashesByStatus || []).length === 0; text: "No crashes yet"; color: Theme.muted }
        Repeater {
            model: page.board.crashesByStatus || []
            delegate: Bar { required property var modelData; name: Theme.label(modelData.status); value: modelData.count; max: page.maxOf(page.board.crashesByStatus, "count"); tone: Theme.statusColor(modelData.status) }
        }
    }
    Card {
        visible: page.reports
        title: "Invoices by status"
        Text { visible: (page.board.invoicesByStatus || []).length === 0; text: "No invoices yet"; color: Theme.muted }
        Repeater {
            model: page.board.invoicesByStatus || []
            delegate: Bar { required property var modelData; name: Theme.label(modelData.status); value: modelData.count; max: page.maxOf(page.board.invoicesByStatus, "count"); tone: Theme.statusColor(modelData.status) }
        }
    }
    Card {
        visible: page.reports
        title: "Approved and not yet paid, by dealer"
        Text { visible: (page.board.pendingByDealer || []).length === 0; text: "Nothing pending"; color: Theme.muted }
        Repeater {
            model: page.board.pendingByDealer || []
            delegate: Bar {
                required property var modelData
                name: modelData.dealerName; value: modelData.outstanding; max: page.maxOf(page.board.pendingByDealer, "outstanding")
                tone: Theme.accent; shownValue: Theme.money(modelData.outstanding)
            }
        }
    }
}
