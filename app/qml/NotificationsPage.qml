import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

ListPage {
    id: page
    title: "Notifications"
    emptyText: "No notifications"
    chips: [{ key: "UNREAD", label: "New" }, { key: "ALL", label: "All" }]
    filter: function(row, text, chip) {
        if (chip === "UNREAD" && row.readAt) return false
        return Theme.matches(text, [row.title || "", row.body || ""])
    }
    function load() {
        loading = true
        Api.get("/api/notifications", function(ok, data, error, cached) {
            loading = false; failure = ok ? "" : error; fromCache = cached
            if (ok) rows = data.notifications
        })
    }
    function openOne(n) {
        if (!n.readAt) Api.call("POST", "/api/notifications/" + n.notificationId + "/read", {}, function() { Theme.changed("notifications") })
        if (n.invoiceId && (Api.can("invoice.prepare") || Api.can("invoice.verify") || Api.can("invoice.approve") || Api.can("payment.record") || Api.can("payment.view_own") || Api.can("report.view")))
            Theme.open("InvoicePage", { invoiceId: n.invoiceId })
        else if (n.crashId) Theme.open("CrashPage", { crashId: n.crashId })
        else load()
    }
    delegate: Card {
        required property var modelData
        width: ListView.view.width
        spacing: 3
        RowLayout {
            Layout.fillWidth: true
            Rectangle { visible: !modelData.readAt; width: 9; height: 9; radius: 5; color: Theme.accent }
            Text { text: modelData.title || ""; color: Theme.navy; font.pixelSize: 15; font.bold: !modelData.readAt; Layout.fillWidth: true; wrapMode: Text.Wrap }
        }
        Text { visible: !!modelData.body; text: modelData.body || ""; color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true; wrapMode: Text.Wrap }
        Text { text: Theme.fmtDateTime(modelData.createdAt); color: Theme.muted; font.pixelSize: 12 }
        TapHandler { onTapped: page.openOne(modelData) }
    }
}
