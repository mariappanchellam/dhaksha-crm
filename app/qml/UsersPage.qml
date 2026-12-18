import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Accounts: approve new ones against their key fingerprint, set roles, block,
// and approve the key of a new password. A dealer admin sees its own dealer only.
ListPage {
    id: page
    title: "Users"
    searchHint: "Search name, user name, dealer"
    emptyText: "No users"
    chips: [{ key: "WAITING", label: "Waiting" }, { key: "ALL", label: "All" }]
    property var roles: []
    readonly property var dealerRoles: [{ roleCode: "DEALER_ADMIN", scope: "DEALER" }, { roleCode: "DEALER_TECHNICIAN", scope: "DEALER" }, { roleCode: "DEALER_ACCOUNTS", scope: "DEALER" }]
    function waiting(u) {
        if (u.status === "PENDING_APPROVAL") return true
        var approved = 0
        for (var i = 0; i < u.keys.length; ++i) if (u.keys[i].approvedAt && !u.keys[i].revokedAt) ++approved
        for (var j = 0; j < u.keys.length; ++j) if (!u.keys[j].approvedAt && !u.keys[j].revokedAt && approved > 0) return true
        return false
    }
    filter: function(row, text, chip) {
        if (chip === "WAITING" && !waiting(row)) return false
        return Theme.matches(text, [row.fullName, row.login, row.dealerName || "", row.customerName || "", row.roles.join(" ")])
    }
    function load() {
        loading = true
        Api.call("GET", "/api/users", null, function(ok, data, error) {
            loading = false; failure = ok ? "" : error
            if (ok) rows = data.users
        })
        if (Api.can("user.manage_all"))
            Api.call("GET", "/api/roles", null, function(ok, data) { if (ok) roles = data.roles })
        else roles = dealerRoles
    }
    function roleOptions(u) {
        var out = []
        for (var i = 0; i < roles.length; ++i)
            if (roles[i].scope === u.party || (u.party === "CHENNAI" && roles[i].scope !== "DEALER" && roles[i].scope !== "CUSTOMER"))
                out.push({ value: roles[i].roleCode, label: Theme.label(roles[i].roleCode) + (roles[i].description ? "  –  " + roles[i].description : "") })
        return out
    }
    function approve(u) {
        var key = u.keys.length ? u.keys[u.keys.length - 1].fingerprint : ""
        form.show({ title: "Approve " + u.fullName, okText: "Approve",
            text: "Ask the person to read the key fingerprint from their screen. Approve only if it is the same:\n\n" + key,
            fields: [{ key: "roles", label: "Roles", type: "multi", options: roleOptions(u), value: u.party === "CUSTOMER" ? ["CUSTOMER"] : [], required: true }],
            onOk: function(v) { act("POST", "/api/users/" + u.userId + "/approve", v, null, u.fullName + " can sign in now.") } })
    }
    function setRoles(u) {
        form.show({ title: "Roles of " + u.fullName, okText: "Save", fields: [{ key: "roles", label: "Roles", type: "multi", options: roleOptions(u), value: u.roles, required: true }],
            onOk: function(v) { act("PUT", "/api/users/" + u.userId + "/roles", v, null, "Roles saved.") } })
    }
    delegate: Card {
        id: row
        required property var modelData
        width: ListView.view.width
        spacing: 4
        RowLayout {
            Layout.fillWidth: true
            Text { text: row.modelData.fullName + "  (" + row.modelData.login + ")"; color: Theme.navy; font.pixelSize: 15; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
            Badge { text: Theme.label(row.modelData.status); tone: Theme.statusColor(row.modelData.status) }
        }
        Text { text: [Theme.label(row.modelData.party), row.modelData.dealerName, row.modelData.customerName, row.modelData.mobile].filter(function(x) { return !!x }).join("  ·  "); color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true; wrapMode: Text.Wrap }
        Text { visible: row.modelData.roles.length > 0; text: row.modelData.roles.map(function(r) { return Theme.label(r) }).join(", "); color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.Wrap }
        Repeater {
            model: row.modelData.keys.filter(function(k) { return !k.revokedAt })
            delegate: RowLayout {
                required property var modelData
                Layout.fillWidth: true
                Text { text: "Key " + modelData.fingerprint + (modelData.approvedAt ? "" : "  ·  not approved yet"); color: modelData.approvedAt ? Theme.muted : Theme.accent; font.pixelSize: 12; Layout.fillWidth: true }
                Btn { visible: !modelData.approvedAt && row.modelData.status === "ACTIVE"; text: "Approve new password"; flat: true
                         onClicked: page.form.show({ title: "Approve the new password of " + row.modelData.fullName + "?", okText: "Approve",
                             text: "Check the fingerprint with the person first:\n\n" + modelData.fingerprint + "\n\nThe old password stops working.",
                             onOk: function() { page.act("POST", "/api/users/" + row.modelData.userId + "/keys/" + modelData.keyId + "/approve", {}, null, "New password approved.") } }) }
            }
        }
        Flow {
            Layout.fillWidth: true
            spacing: 8
            Btn { visible: row.modelData.status === "PENDING_APPROVAL"; text: "Approve"; highlighted: true; onClicked: page.approve(row.modelData) }
            Btn { visible: row.modelData.status === "ACTIVE" && row.modelData.userId !== Api.user.id; text: "Roles"; flat: true; onClicked: page.setRoles(row.modelData) }
            Btn { visible: row.modelData.status === "ACTIVE" && row.modelData.userId !== Api.user.id; text: "Block"; flat: true
                     onClicked: page.form.show({ title: "Block " + row.modelData.fullName + "?", text: "The person is signed out and cannot sign in.", okText: "Block", danger: true,
                         onOk: function() { page.act("POST", "/api/users/" + row.modelData.userId + "/status", { status: "BLOCKED" }, null, "Blocked.") } }) }
            Btn { visible: row.modelData.status === "BLOCKED"; text: "Unblock"; onClicked: page.act("POST", "/api/users/" + row.modelData.userId + "/status", { status: "ACTIVE" }, null, "Unblocked.") }
        }
    }
}
