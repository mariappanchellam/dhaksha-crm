import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// A scrolling page: children are placed in a centred column. Pages set `title`
// and implement load(); the home screen shows the title and calls load() when
// the page comes to the front again.
Page {
    id: page
    property bool loading: false
    property bool fromCache: false     // showing what was seen last, because there is no connection
    property string failure
    default property alias content: column.data
    property alias form: formDialog
    function load() {}
    // Runs a change on the server, shows the error or the given success text, then reloads.
    function act(method, path, body, done, okText) {
        loading = true
        Api.call(method, path, body === undefined ? null : body, function(ok, data, error) {
            loading = false
            if (!ok) { Theme.error(error); return }
            if (okText) Theme.notify(okText)
            if (done) done(data); else load()
        })
    }
    background: Rectangle { color: Theme.bg }

    Flickable {
        id: flick
        anchors.fill: parent
        contentHeight: column.implicitHeight + 32
        clip: true
        ScrollBar.vertical: ScrollBar {}
        ColumnLayout {
            id: column
            x: Math.max(12, (flick.width - width) / 2)
            y: 12
            width: Math.min(flick.width - 24, 780)
            spacing: 12
            Rectangle {
                visible: page.fromCache
                Layout.fillWidth: true
                implicitHeight: offlineText.implicitHeight + 16
                radius: 8; color: "#FBEFD5"
                Text {
                    id: offlineText
                    anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; margins: 10 }
                    text: "No connection. This is what was on the screen last time."
                    color: "#7A5300"; font.pixelSize: 13; wrapMode: Text.Wrap
                }
            }
            Text {
                visible: page.failure !== ""
                text: page.failure
                color: Theme.bad; font.pixelSize: 14
                Layout.fillWidth: true; wrapMode: Text.Wrap
            }
        }
    }
    BusyIndicator { anchors.centerIn: parent; running: page.loading; visible: running }
    FormDialog { id: formDialog }
}
