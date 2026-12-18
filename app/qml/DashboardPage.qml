import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Crashes by status, open invoices by SLA colour, money pending by dealer.
PageBase {
    id: page
    title: "Dashboard"
    property var board: ({})
    function load() {
        loading = true
        Api.get("/api/dashboard", function(ok, d, error, cached) {
            loading = false; failure = ok ? "" : error; fromCache = cached
            if (ok) board = d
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
        title: "Crashes by status"
        Text { visible: (page.board.crashesByStatus || []).length === 0; text: "No crashes yet"; color: Theme.muted }
        Repeater {
            model: page.board.crashesByStatus || []
            delegate: Bar { required property var modelData; name: Theme.label(modelData.status); value: modelData.count; max: page.maxOf(page.board.crashesByStatus, "count"); tone: Theme.statusColor(modelData.status) }
        }
    }
    Card {
        title: "Invoices by status"
        Text { visible: (page.board.invoicesByStatus || []).length === 0; text: "No invoices yet"; color: Theme.muted }
        Repeater {
            model: page.board.invoicesByStatus || []
            delegate: Bar { required property var modelData; name: Theme.label(modelData.status); value: modelData.count; max: page.maxOf(page.board.invoicesByStatus, "count"); tone: Theme.statusColor(modelData.status) }
        }
    }
    Card {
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
