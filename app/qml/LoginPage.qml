import QtQuick
import QtQuick.Controls
import QtQuick.Controls.Material
import QtQuick.Layouts

// Sign in, create an account, or ask for a new password.
Item {
    id: page
    property string mode: "signin"          // "signin" | "register" | "reset"
    property string who: "DEALER"           // party of a new account

    function submit() {
        errorText.text = ""
        if (!Api.fixedServer) Api.serverUrl = server.text
        if (Api.serverUrl === "") { errorText.text = "Enter the server address you received from Dhaksha."; return }
        if (mode === "signin") { Api.login(login.text, password.text); return }
        if (password.text !== password2.text) { errorText.text = "The two passwords do not match."; return }
        if (mode === "reset") { Api.requestPasswordReset(login.text, password.text); return }
        Api.registerAccount({
            login: login.text, fullName: fullName.text, mobile: mobile.text, party: setupCode.text !== "" ? "CHENNAI" : page.who,
            dealerCode: page.who === "DEALER" ? partyCode.text : "", customerCode: page.who === "CUSTOMER" ? partyCode.text : "",
            setupCode: setupCode.text
        }, password.text)
    }

    Connections {
        target: Api
        function onLoginFailed(message) { errorText.text = message }
        function onRegistered(name, pendingApproval, keyFingerprint) {
            if (!pendingApproval) { Api.login(name, password.text); return }
            page.mode = "signin"
            password.text = ""; password2.text = ""
            waitDialog.note = "Your account has to be approved before you can sign in. Tell the person who approves it this key fingerprint, so they can be sure the account is yours:"
            waitDialog.fingerprint = keyFingerprint
            waitDialog.open()
        }
        function onResetRequested(keyFingerprint) {
            page.mode = "signin"
            password.text = ""; password2.text = ""
            waitDialog.note = "Your new password works after an administrator approves it. Tell them this key fingerprint:"
            waitDialog.fingerprint = keyFingerprint
            waitDialog.open()
        }
    }

    Dialog {
        id: waitDialog
        property string fingerprint
        property string note
        parent: Overlay.overlay
        anchors.centerIn: parent
        width: Math.min(parent ? parent.width - 32 : 400, 460)
        modal: true
        title: "Waiting for approval"
        standardButtons: Dialog.Ok
        contentItem: ColumnLayout {
            spacing: 12
            Text { Layout.fillWidth: true; wrapMode: Text.Wrap; color: Theme.text; font.pixelSize: 14; lineHeight: 1.2; text: waitDialog.note }
            Rectangle {
                Layout.alignment: Qt.AlignHCenter
                implicitWidth: fp.implicitWidth + 32; implicitHeight: 44; radius: 8; color: Theme.soft
                TextEdit { id: fp; anchors.centerIn: parent; readOnly: true; selectByMouse: true; text: waitDialog.fingerprint; color: Theme.navy; font.pixelSize: 18; font.bold: true }
            }
        }
    }

    Rectangle { anchors.fill: parent; gradient: Gradient { GradientStop { position: 0; color: Theme.navy } GradientStop { position: 1; color: Theme.primary } } }

    Flickable {
        anchors.fill: parent
        contentHeight: card.height + 48
        clip: true
        Rectangle {
            id: card
            x: (parent.width - width) / 2
            y: Math.max(24, (page.height - height) / 2)
            width: Math.min(page.width - 24, 440)
            height: form.implicitHeight + 44
            radius: 16
            color: Theme.card
            ColumnLayout {
                id: form
                anchors { left: parent.left; right: parent.right; top: parent.top; margins: 22 }
                spacing: 10
                Text { text: "Dhaksha CRM"; color: Theme.navy; font.pixelSize: 26; font.bold: true }
                Text {
                    text: page.mode === "signin" ? "Sign in" : page.mode === "register" ? "Create an account" : "Forgotten password"
                    color: Theme.muted; font.pixelSize: 15
                }
                Field {
                    id: server
                    objectName: "serverField"
                    visible: !Api.fixedServer
                    label: "Server address"
                    text: Api.serverUrl
                    placeholderText: "https://…"
                    inputMethodHints: Qt.ImhUrlCharactersOnly | Qt.ImhNoAutoUppercase
                }
                Field {
                    id: login
                    objectName: "loginField"
                    label: "User name"
                    text: Api.lastLogin
                    inputMethodHints: Qt.ImhNoAutoUppercase | Qt.ImhNoPredictiveText
                }
                Field { id: fullName; visible: page.mode === "register"; label: "Full name" }
                Field { id: mobile; visible: page.mode === "register"; label: "Mobile number"; inputMethodHints: Qt.ImhDialableCharactersOnly }
                ColumnLayout {
                    visible: page.mode === "register" && setupCode.text === ""
                    spacing: 2
                    Text { text: "I work for"; color: Theme.muted; font.pixelSize: 12 }
                    RowLayout {
                        spacing: 6
                        Repeater {
                            model: [{ key: "DEALER", label: "A dealer" }, { key: "CUSTOMER", label: "A customer" }, { key: "CHENNAI", label: "Dhaksha" }]
                            delegate: Btn {
                                required property var modelData
                                text: modelData.label
                                flat: page.who !== modelData.key
                                highlighted: page.who === modelData.key
                                onClicked: page.who = modelData.key
                            }
                        }
                    }
                }
                Field {
                    id: partyCode
                    visible: page.mode === "register" && page.who !== "CHENNAI" && setupCode.text === ""
                    label: page.who === "DEALER" ? "Dealer code (from Dhaksha, e.g. DLR-0003)" : "Customer code (from Dhaksha, e.g. CUST-0012)"
                    inputMethodHints: Qt.ImhNoPredictiveText
                }
                Field {
                    id: password
                    objectName: "passwordField"
                    label: page.mode === "signin" ? "Password" : "New password (at least 10 characters)"
                    echoMode: TextInput.Password
                    onAccepted: page.submit()
                }
                Field { id: password2; visible: page.mode !== "signin"; label: "Repeat the password"; echoMode: TextInput.Password; onAccepted: page.submit() }
                Field {
                    id: setupCode
                    visible: page.mode === "register" && firstAdmin.checked
                    label: "Setup code (printed by the server at its first start)"
                }
                CheckBox { id: firstAdmin; visible: page.mode === "register"; text: "I am setting up the first administrator"; onToggled: if (!checked) setupCode.text = "" }
                Text {
                    visible: page.mode !== "signin"
                    text: "Your password never leaves this device. It cannot be recovered: if you forget it, an administrator has to approve a new one."
                    color: Theme.muted; font.pixelSize: 12
                    Layout.fillWidth: true; wrapMode: Text.Wrap
                }
                Text { id: errorText; objectName: "loginError"; visible: text !== ""; color: Theme.bad; font.pixelSize: 13; Layout.fillWidth: true; wrapMode: Text.Wrap }
                Btn {
                    objectName: "loginButton"
                    Layout.fillWidth: true
                    highlighted: true
                    implicitHeight: 52
                    text: page.mode === "signin" ? "Sign in" : page.mode === "register" ? "Create account" : "Ask for the new password"
                    onClicked: page.submit()
                }
                RowLayout {
                    Layout.fillWidth: true
                    Btn { flat: true; text: page.mode === "signin" ? "Create an account" : "Back to sign in"; onClicked: { errorText.text = ""; page.mode = page.mode === "signin" ? "register" : "signin" } }
                    Item { Layout.fillWidth: true }
                    Btn { flat: true; visible: page.mode === "signin"; text: "Forgot password"; onClicked: { errorText.text = ""; page.mode = "reset" } }
                }
                Text { text: "Version " + Api.version; color: Theme.muted; font.pixelSize: 11; Layout.alignment: Qt.AlignHCenter }
            }
        }
    }
}
