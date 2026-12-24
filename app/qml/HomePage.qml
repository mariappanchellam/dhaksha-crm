import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// The signed-in shell: menu (side panel on a wide screen, drawer on a phone),
// title bar and the stack of pages. The menu shows only what the user's
// permissions allow; the server checks every request again.
Item {
    id: home
    readonly property bool wide: width >= 960
    property int unread: 0
    readonly property var menu: {
        var c = function(p) { return Api.can(p) }
        var all = [
            { page: "DashboardPage", label: "Dashboard", show: c("report.view") || c("price.view_customer") || c("price.view_dealer") },
            { page: "CrashListPage", label: "Crashes", show: c("crash.view_own") || c("crash.view_all") },
            { page: "ReportCrashPage", label: "Report a crash", show: c("crash.report") },
            { page: "StockPage", label: "Stock", show: c("inventory.view_own") || c("inventory.view_all") },
            { page: "PartsRequestsPage", label: "Parts requests", show: c("inventory.request") || c("inventory.dispatch") || c("inventory.view_all") },
            { page: "TransfersPage", label: "Dispatches", show: c("inventory.request") || c("inventory.dispatch") || c("inventory.view_all") },
            { page: "PartsInvoiceListPage", label: "Parts invoices", show: c("parts_invoice.view_all") || c("parts_invoice.view_own") || c("parts_invoice.raise") },
            { page: "InvoiceListPage", label: "Invoices", show: c("invoice.prepare") || c("invoice.verify") || c("invoice.approve") || c("payment.record") || c("payment.view_own") || c("report.view") },
            { page: "PaymentsPage", label: "Payments", show: c("payment.record") || c("payment.view_own") },
            { page: "PricesPage", label: "Price list", show: c("price.view_customer") || c("price.view_dealer") },
            { page: "MastersPage", label: "Masters", show: Api.party === "CHENNAI" },
            { page: "UsersPage", label: "Users", show: c("user.manage_all") || c("user.manage_own") },
            { page: "NotificationsPage", label: "Notifications", show: true },
            { page: "SettingsPage", label: "My account", show: true }
        ]
        return all.filter(function(e) { return e.show })
    }
    property string current: menu.length ? menu[0].page : ""

    function create(page, properties) {
        var component = Qt.createComponent("DhakshaCrm", page)
        if (component.status !== Component.Ready) { console.warn("cannot open", page, component.errorString()); return null }
        return component.createObject(null, properties || {})
    }
    // Menu choice: replaces everything on the stack.
    function show(page) {
        var item = create(page)
        if (!item) return
        current = page
        stack.replace(null, item, StackView.Immediate)
        if (item.load) item.load()
        drawer.close()
    }
    // A page opened from another page: goes on top, Back returns.
    function push(page, properties) {
        var item = create(page, properties)
        if (!item) return
        stack.push(item)
        if (item.load) item.load()
    }
    function goBack() {
        if (drawer.opened && !wide) { drawer.close(); return true }
        if (stack.depth > 1) { stack.pop(); if (stack.currentItem && stack.currentItem.load) stack.currentItem.load(); return true }
        return false
    }
    function refreshUnread() {
        Api.call("GET", "/api/notifications?unread=1", null, function(ok, data) {
            if (!ok) return
            var n = 0
            for (var i = 0; i < data.notifications.length; ++i) if (!data.notifications[i].readAt) ++n
            home.unread = n
        })
    }
    Component.onCompleted: { if (current !== "") show(current); refreshUnread() }
    Timer { interval: 120000; running: true; repeat: true; onTriggered: home.refreshUnread() }
    Connections {
        target: Theme
        function onOpen(page, properties) { home.push(page, properties) }
        function onChanged(what) { if (what === "notifications") home.refreshUnread() }
    }
    Shortcut { sequences: ["Esc", "Back"]; onActivated: home.goBack() }

    component MenuList: ListView {
        clip: true
        model: home.menu
        header: Rectangle {
            width: ListView.view.width; height: 96; color: Theme.navy
            Column {
                anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; margins: 16 }
                spacing: 3
                Text { text: "Dhaksha CRM"; color: "white"; font.pixelSize: 19; font.bold: true }
                Text { text: Api.user.fullName || ""; color: "#CFE3DA"; font.pixelSize: 13; width: parent.width; elide: Text.ElideRight }
                Text { text: (Api.user.roles || []).map(function(r) { return Theme.label(r) }).join(", "); color: "#9FC1B3"; font.pixelSize: 11; width: parent.width; elide: Text.ElideRight }
            }
        }
        delegate: ItemDelegate {
            required property var modelData
            width: ListView.view.width
            highlighted: home.current === modelData.page
            contentItem: RowLayout {
                Text { text: modelData.label; color: Theme.text; font.pixelSize: 15; font.bold: home.current === modelData.page; Layout.fillWidth: true }
                Badge { visible: modelData.page === "NotificationsPage" && home.unread > 0; text: String(home.unread); tone: Theme.accent }
                Badge { visible: modelData.page === "SettingsPage" && Api.outbox.length > 0; text: Api.outbox.length + " waiting"; tone: Theme.warn }
            }
            onClicked: home.show(modelData.page)
        }
    }

    Rectangle {
        id: side
        visible: home.wide
        width: home.wide ? 250 : 0
        height: parent.height
        color: Theme.card
        MenuList { anchors.fill: parent }
        Rectangle { anchors.right: parent.right; width: 1; height: parent.height; color: Theme.line }
    }
    Drawer {
        id: drawer
        width: Math.min(home.width * 0.82, 300)
        height: home.height
        interactive: !home.wide
        MenuList { anchors.fill: parent }
    }

    ColumnLayout {
        anchors { left: side.right; right: parent.right; top: parent.top; bottom: parent.bottom }
        spacing: 0
        Rectangle {
            Layout.fillWidth: true
            implicitHeight: 56
            color: Theme.primary
            RowLayout {
                anchors.fill: parent; anchors.leftMargin: 4; anchors.rightMargin: 8
                ToolButton {
                    visible: stack.depth > 1 || !home.wide
                    text: stack.depth > 1 ? "‹" : "☰"
                    font.pixelSize: stack.depth > 1 ? 30 : 22
                    Material.foreground: "white"
                    onClicked: stack.depth > 1 ? home.goBack() : drawer.open()
                }
                Text {
                    text: stack.currentItem && stack.currentItem.title ? stack.currentItem.title : ""
                    color: "white"; font.pixelSize: 18; font.bold: true
                    Layout.fillWidth: true; Layout.leftMargin: 8; elide: Text.ElideRight
                }
                Badge { visible: !Api.online || Api.offlineSession; text: "Offline"; tone: "#FFD27A"; color: "#33FFFFFF" }
                ToolButton {
                    text: "⟳"
                    font.pixelSize: 22
                    Material.foreground: "white"
                    onClicked: { if (stack.currentItem && stack.currentItem.load) stack.currentItem.load(); home.refreshUnread(); Api.flushOutbox() }
                }
            }
        }
        StackView {
            id: stack
            objectName: "pageStack"
            Layout.fillWidth: true; Layout.fillHeight: true
            clip: true
        }
    }
}
