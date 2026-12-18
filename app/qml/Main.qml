import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material

ApplicationWindow {
    id: window
    width: 1120
    height: 780
    minimumWidth: 340
    minimumHeight: 520
    visible: true
    title: "Dhaksha CRM"
    color: Theme.bg
    property bool signedIn: false

    Material.theme: Material.Light
    Material.primary: Theme.primary
    Material.accent: Theme.primary
    Material.containerStyle: Material.Filled

    StackView {
        id: stack
        objectName: "rootStack"
        anchors.fill: parent
        initialItem: loginPage
        replaceEnter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: 220 } }
        replaceExit: Transition { NumberAnimation { property: "opacity"; from: 1; to: 0; duration: 160 } }
    }
    Component { id: loginPage; LoginPage {} }
    Component { id: homePage; HomePage {} }

    Connections {
        target: Api
        // Only when somebody signs in or out: an offline session that becomes a real one keeps its page.
        function onUserChanged() {
            if (Api.loggedIn === window.signedIn) return
            window.signedIn = Api.loggedIn
            stack.replace(null, Api.loggedIn ? homePage : loginPage)
        }
        function onSessionExpired() { Theme.error("Your session has ended. Please sign in again.") }
        function onOutboxDelivered(title) { Theme.notify("Sent: " + title); Theme.changed("outbox") }
        function onOutboxRefused(title, message) { Theme.error("Not accepted: " + title + ". " + message) }
    }

    // Android back button / Esc: go back one page instead of closing the app.
    onClosing: function(close) {
        if (Api.loggedIn && stack.currentItem && stack.currentItem.goBack && stack.currentItem.goBack())
            close.accepted = false
    }

    // ---- toast -------------------------------------------------------------
    Connections {
        target: Theme
        function onToast(message, isError) {
            console.debug(isError ? "message (error):" : "message:", message)
            toastText.text = message
            toast.isError = isError
            toast.shown = true
            toastTimer.interval = isError ? 6500 : 3800
            toastTimer.restart()
        }
    }
    Rectangle {
        id: toast
        property bool shown: false
        property bool isError: false
        z: 1000
        parent: Overlay.overlay
        anchors.horizontalCenter: parent ? parent.horizontalCenter : undefined
        y: shown ? parent.height - height - 28 : parent.height + 10
        opacity: shown ? 1 : 0
        width: Math.min(parent ? parent.width - 32 : 300, toastText.implicitWidth + 48)
        height: toastText.implicitHeight + 26
        radius: 12
        color: isError ? Theme.bad : Theme.navy
        Behavior on y { NumberAnimation { duration: 260; easing.type: Easing.OutCubic } }
        Behavior on opacity { NumberAnimation { duration: 200 } }
        Text {
            id: toastText
            anchors.centerIn: parent
            width: Math.min(implicitWidth, window.width - 80)
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            color: "white"; font.pixelSize: 14
        }
        Timer { id: toastTimer; interval: 3800; onTriggered: toast.shown = false }
        TapHandler { onTapped: toast.shown = false }
    }

    // ---- busy overlay (key derivation / sign-in) ----------------------------
    Rectangle {
        anchors.fill: parent
        z: 900
        color: "#99152A22"
        visible: opacity > 0
        opacity: Api.busy ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: 160 } }
        MouseArea { anchors.fill: parent; hoverEnabled: true }
        Column {
            anchors.centerIn: parent
            spacing: 16
            BusyIndicator { anchors.horizontalCenter: parent.horizontalCenter; running: Api.busy; Material.accent: "white" }
            Text { text: Api.busyText; color: "white"; font.pixelSize: 16 }
        }
    }
}
