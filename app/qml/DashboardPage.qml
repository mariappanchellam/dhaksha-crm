import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The first screen: the materials with their prices (what this person may see of them), and for
// Chennai and dealer roles with reports the crashes by status, open invoices by SLA colour and money pending.
PageBase {
    id: page
    title: "Dashboard"
    property var board: ({})
    readonly property var kpi: board.kpi || ({})
    readonly property bool reports: Api.can("report.view")
    readonly property bool prices: Api.can("price.view_customer") || Api.can("price.view_dealer")
    property var materials: []
    property bool pictures: true        // tiles with the picture of each material, or a plain list
    property var stock: ({})          // material code -> free quantity, where this person may see stock
    readonly property var shownMaterials: {
        var out = []
        for (var i = 0; i < materials.length; ++i)
            if (Theme.matches(materialSearch.text, [materials[i].materialCode || "", materials[i].description || "", materials[i].hsnCode || ""])) out.push(materials[i])
        return out
    }
    // An administrator sets or replaces the photo of a material by tapping its tile.
    function choosePhoto(m) {
        form.show({ title: m.materialCode + "  " + m.description, okText: "Choose a photo",
            text: "Choose a photo for this material (JPEG or PNG, up to 2 MB). Every dealer, technician and customer then sees it."
                  + (m.imageVersion > 0 ? " To remove a photo, open Masters, Components." : ""),
            fields: [],
            onOk: function() {
                Api.pickFile("Pictures (*.jpg *.jpeg *.png)", function(name, base64) {
                    act("POST", "/api/components/" + m.componentId + "/image", { image: base64 }, function() { page.load() }, "Photo saved.")
                })
            } })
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

    // ---- key figures: tap one to open the list behind it ----
    GridLayout {
        visible: page.reports
        Layout.fillWidth: true
        columns: width >= 620 ? 4 : 2
        columnSpacing: 10; rowSpacing: 10
        StatCard { title: "Open crashes"; value: page.kpi.openCrashes || 0; tint: Theme.accent; clickable: true
                   hint: (page.kpi.waitingForChennai || 0) + " waiting for Chennai"; onClicked: Theme.open("CrashListPage", {}) }
        StatCard { title: "Open invoices"; value: page.kpi.openInvoices || 0; tint: Theme.primary; clickable: true
                   hint: (page.kpi.draftInvoices || 0) + " more still in draft"; onClicked: Theme.open("InvoiceListPage", {}) }
        StatCard { title: "Past day 15"; value: page.kpi.breached || 0; tint: Theme.bad; clickable: true
                   hint: (page.kpi.breached || 0) > 0 ? "needs attention first" : "none: on target"; onClicked: Theme.open("InvoiceListPage", { band: "RED" }) }
        StatCard { title: "Approved, not yet paid"; value: page.kpi.outstanding || 0; money: true; tint: "#7A4CD0"
                   hint: (page.board.pendingByDealer || []).length === 1 ? "1 dealer" : (page.board.pendingByDealer || []).length + " dealers" }
        StatCard { title: "Crashes this month"; value: page.kpi.crashesThisMonth || 0; tint: Theme.accent
                   hint: (page.kpi.closedThisMonth || 0) + " closed this month" }
        StatCard { title: "Invoices paid this month"; value: page.kpi.invoicesPaidThisMonth || 0; tint: Theme.good; hint: "fully paid" }
        StatCard { title: "Days to payment"; value: page.kpi.avgDaysToPayment || 0; decimals: 1; tint: (page.kpi.avgDaysToPayment || 0) > 15 ? Theme.bad : Theme.good
                   hint: "average, target 15" }
        StatCard { title: "Drones in service"; value: page.kpi.drones || 0; tint: Theme.navy
                   hint: (page.kpi.dealers || 0) + " dealers  ·  " + page.materials.length + " materials" }
    }
    // ---- the last 14 days: crashes reported and closed, as bars per day ----
    Card {
        visible: page.reports
        RowLayout {
            Layout.fillWidth: true
            spacing: 6
            Text { text: "Last 14 days"; color: Theme.navy; font.pixelSize: 15; font.bold: true; Layout.fillWidth: true }
            Rectangle { width: 10; height: 10; radius: 2; color: Theme.accent }
            Text { text: "reported"; color: Theme.muted; font.pixelSize: 11 }
            Rectangle { width: 10; height: 10; radius: 2; color: Theme.primary; Layout.leftMargin: 6 }
            Text { text: "closed"; color: Theme.muted; font.pixelSize: 11 }
            Rectangle { width: 10; height: 10; radius: 2; color: "#7A4CD0"; Layout.leftMargin: 6 }
            Text { text: "invoices in"; color: Theme.muted; font.pixelSize: 11 }
        }
        Item {
            id: chart
            objectName: "dailyChart"
            Layout.fillWidth: true
            Layout.preferredHeight: 170
            readonly property real peak: {
                var m = 1, d = page.board.daily || []
                for (var i = 0; i < d.length; ++i) m = Math.max(m, d[i].reported, d[i].closed, d[i].submitted)
                return m
            }
            Repeater {
                model: page.board.daily || []
                Item {
                    id: day
                    required property var modelData
                    required property int index
                    width: chart.width / Math.max(1, (page.board.daily || []).length); height: chart.height
                    x: index * width
                    readonly property real plot: height - 36
                    Rectangle { y: day.plot + 16; width: parent.width; height: 1; color: Theme.line }
                    Repeater {
                        model: [{ v: day.modelData.reported, c: Theme.accent }, { v: day.modelData.closed, c: Theme.primary }, { v: day.modelData.submitted, c: "#7A4CD0" }]
                        Rectangle {
                            id: bar
                            required property var modelData
                            required property int index
                            readonly property real barW: Math.max(3, Math.min(12, day.width * 0.24))
                            x: day.width / 2 - barW * 1.5 - 1 + index * (barW + 1)
                            width: barW; radius: 2; color: modelData.c
                            height: bar.modelData.v / chart.peak * day.plot
                            y: day.plot + 16 - height
                            Behavior on height { NumberAnimation { duration: 600; easing.type: Easing.OutCubic } }
                            Text { visible: bar.modelData.v > 0 && day.width > 34; anchors.bottom: parent.top; anchors.horizontalCenter: parent.horizontalCenter; text: bar.modelData.v; color: Theme.muted; font.pixelSize: 9 }
                        }
                    }
                    Text {
                        anchors.bottom: parent.bottom; anchors.horizontalCenter: parent.horizontalCenter
                        visible: chart.width > 620 || day.index % 2 === 1
                        text: day.modelData.label; color: Theme.muted; font.pixelSize: 9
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
            text: Api.can("price.manage") ? "No price list is in force yet. Load the Excel price list under Masters, Price lists, and approve it."
                                          : "No price list is in force yet. An inventory manager loads it from the Excel price list."
            color: Theme.muted; font.pixelSize: 14; Layout.fillWidth: true; wrapMode: Text.Wrap
        }
        Text {
            visible: page.materials.length > 0
            text: page.shownMaterials.length + " of " + page.materials.length + " materials"
            color: Theme.muted; font.pixelSize: 12
        }
        RowLayout {
            visible: page.materials.length > 0
            spacing: 6
            Btn { text: "Pictures"; flat: !page.pictures; highlighted: page.pictures; implicitHeight: 36; onClicked: page.pictures = true }
            Btn { text: "List"; flat: page.pictures; highlighted: !page.pictures; implicitHeight: 36; onClicked: page.pictures = false }
        }
        // ---- pictures: one tile per material, as in Dhaksha Inventory ----
        GridView {
            id: materialGrid
            objectName: "materialGrid"
            visible: page.materials.length > 0 && page.pictures
            Layout.fillWidth: true
            implicitHeight: Math.min(contentHeight, 560)
            clip: true
            readonly property int columns: Math.max(2, Math.floor(width / 170))
            cellWidth: Math.floor(width / columns)
            cellHeight: cellWidth + 74
            model: page.shownMaterials
            cacheBuffer: 600
            ScrollBar.vertical: ScrollBar {}
            delegate: Item {
                id: tile
                required property var modelData
                width: materialGrid.cellWidth
                height: materialGrid.cellHeight
                Rectangle {
                    anchors.fill: parent; anchors.margins: 5
                    radius: 10; color: "white"; border.color: Theme.line
                    clip: true
                    TapHandler { enabled: Api.can("master.manage"); onTapped: page.choosePhoto(tile.modelData) }
                    Rectangle {
                        id: frame
                        x: 6; y: 6; width: parent.width - 12; height: width
                        radius: 8; color: "#E9E5DA"; clip: true
                        Image {
                            anchors.fill: parent
                            source: Api.serverUrl + "/api/components/" + tile.modelData.componentId + "/image?v=" + (tile.modelData.imageVersion || 0)
                            asynchronous: true
                            fillMode: Image.PreserveAspectCrop
                            sourceSize.width: 320
                            opacity: status === Image.Ready ? 1 : 0
                            Behavior on opacity { NumberAnimation { duration: 250 } }
                        }
                    }
                    Column {
                        anchors { left: parent.left; right: parent.right; top: frame.bottom; margins: 8; topMargin: 6 }
                        spacing: 1
                        Text { width: parent.width; text: tile.modelData.materialCode || ""; color: Theme.muted; font.pixelSize: 11; elide: Text.ElideRight }
                        Text { width: parent.width; text: tile.modelData.description || ""; color: Theme.navy; font.pixelSize: 12; font.bold: true; elide: Text.ElideRight; maximumLineCount: 2; wrapMode: Text.Wrap; height: 30 }
                        Text { width: parent.width; text: Theme.money(tile.modelData.customerPriceInclGst); color: Theme.text; font.pixelSize: 14; font.bold: true }
                    }
                }
            }
        }
        ListView {
            id: materialList
            objectName: "materialList"
            visible: page.materials.length > 0 && !page.pictures
            Layout.fillWidth: true
            implicitHeight: Math.min(contentHeight, 380)
            clip: true
            model: page.shownMaterials
            ScrollBar.vertical: ScrollBar {}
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
}
