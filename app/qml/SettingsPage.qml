import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// The signed-in account, what is waiting to be sent, and sign out.
PageBase {
    id: page
    title: "My account"
    Card {
        title: Api.user.fullName || ""
        KeyValue { label: "User name"; value: Api.user.login || "" }
        KeyValue { label: "Works for"; value: Theme.label(Api.party) }
        KeyValue { label: "Roles"; value: (Api.user.roles || []).map(function(r) { return Theme.label(r) }).join(", ") }
        KeyValue { label: "Key fingerprint"; value: Api.keyFingerprint }
        KeyValue { label: "Server"; value: Api.serverUrl }
        KeyValue { label: "App version"; value: Api.version }
        Text { text: "Your password is never stored or sent. This device keeps only your user name, the server address and the lists you looked at last, so that they can be read without a connection."
               color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.Wrap }
    }
    Card {
        title: "Waiting to be sent"
        Text { visible: Api.outbox.length === 0; text: "Nothing is waiting. Crash reports and inspections written without a connection appear here until they are sent."; color: Theme.muted; font.pixelSize: 13; Layout.fillWidth: true; wrapMode: Text.Wrap }
        Repeater {
            model: Api.outbox
            delegate: RowLayout {
                required property var modelData
                Layout.fillWidth: true
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 0
                    Text { text: modelData.title; color: Theme.text; font.pixelSize: 14; Layout.fillWidth: true; wrapMode: Text.Wrap }
                    Text { text: "written " + Theme.fmtDateTime(modelData.queuedAt); color: Theme.muted; font.pixelSize: 12 }
                }
                Btn { text: "Discard"; flat: true
                         onClicked: page.form.show({ title: "Discard “" + modelData.title + "”?", text: "It has not been sent to the server and will be lost.", okText: "Discard", danger: true,
                             onOk: function() { Api.dropOutboxItem(modelData.clientRef) } }) }
            }
        }
        Btn { visible: Api.outbox.length > 0; text: "Send now"; highlighted: true; onClicked: Api.flushOutbox() }
    }
    Btn { objectName: "signOut"; Layout.fillWidth: true; implicitHeight: 52; text: "Sign out"
             onClicked: Api.outbox.length > 0
                 ? page.form.show({ title: "Sign out?", text: "Work that is still waiting stays on this device and is sent after you sign in again.", okText: "Sign out", onOk: function() { Api.logout() } })
                 : Api.logout() }
}
