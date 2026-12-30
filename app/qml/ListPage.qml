import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// A page that is one long, searchable list. The page gives `rows` (all records),
// `filter(row, searchText, chip)`, the `delegate`, and optional filter chips.
Page {
    id: page
    property bool loading: false
    property bool fromCache: false
    property string failure
    property var rows: []
    property var chips: []                 // [{ key, label }]
    property string chip: chips.length ? chips[0].key : ""
    property string emptyText: "Nothing to show"
    property string searchHint: "Search"
    property var filter: function(row, text, chip) { return true }
    property alias delegate: list.delegate
    // Small boxes side by side instead of one row per record: give `tile` (the box) and, if wanted, its size.
    property Component tile: null
    property int tileWidth: 168            // the least width of a box; boxes share the width of the screen evenly
    property int tileHeight: 104
    property alias form: formDialog
    property alias actions: actionRow.data  // buttons shown beside the search box
    // Every list can be saved as a file: the rows that are shown now, as the server sent them for this person.
    function exportShown() { Theme.notify(Api.exportRows(page.title || "list", page.shown)) }
    readonly property var shown: {
        var out = []
        for (var i = 0; i < rows.length; ++i)
            if (filter(rows[i], search.text, chip)) out.push(rows[i])
        return out
    }
    function load() {}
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

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 8
        RowLayout {
            Layout.fillWidth: true
            Layout.maximumWidth: 780
            Layout.alignment: Qt.AlignHCenter
            spacing: 8
            TextField { id: search; Layout.fillWidth: true; placeholderText: page.searchHint; selectByMouse: true }
            RowLayout { id: actionRow; spacing: 6 }
            Btn { objectName: "exportButton"; text: "Export"; flat: true; implicitHeight: 40; enabled: page.shown.length > 0; onClicked: page.exportShown() }
        }
        Flow {
            visible: page.chips.length > 0
            Layout.fillWidth: true
            Layout.maximumWidth: 780
            Layout.alignment: Qt.AlignHCenter
            spacing: 6
            Repeater {
                model: page.chips
                delegate: Btn {
                    required property var modelData
                    text: modelData.label
                    flat: page.chip !== modelData.key
                    highlighted: page.chip === modelData.key
                    implicitHeight: 40
                    onClicked: page.chip = modelData.key
                }
            }
        }
        Rectangle {
            visible: page.fromCache
            Layout.fillWidth: true; Layout.maximumWidth: 780; Layout.alignment: Qt.AlignHCenter
            implicitHeight: 34; radius: 8; color: "#FBEFD5"
            Text { anchors.centerIn: parent; text: "No connection. Showing the list as it was last time."; color: "#7A5300"; font.pixelSize: 13 }
        }
        Text {
            visible: page.failure !== ""
            text: page.failure; color: Theme.bad; font.pixelSize: 14
            Layout.fillWidth: true; Layout.maximumWidth: 780; Layout.alignment: Qt.AlignHCenter; wrapMode: Text.Wrap
        }
        GridView {
            id: grid
            visible: page.tile !== null
            Layout.fillWidth: true; Layout.fillHeight: true
            clip: true
            readonly property int columns: Math.max(2, Math.floor(width / page.tileWidth))
            cellWidth: Math.floor(width / columns)
            cellHeight: page.tileHeight
            model: visible ? page.shown : []
            delegate: page.tile
            ScrollBar.vertical: ScrollBar {}
            Text {
                anchors.centerIn: parent
                visible: grid.count === 0 && !page.loading && page.failure === ""
                text: page.emptyText; color: Theme.muted; font.pixelSize: 15
            }
        }
        ListView {
            id: list
            visible: page.tile === null
            Layout.fillWidth: true; Layout.fillHeight: true
            Layout.maximumWidth: 780
            Layout.alignment: Qt.AlignHCenter
            clip: true
            spacing: 8
            model: visible ? page.shown : []
            ScrollBar.vertical: ScrollBar {}
            Text {
                anchors.centerIn: parent
                visible: list.count === 0 && !page.loading && page.failure === ""
                text: page.emptyText; color: Theme.muted; font.pixelSize: 15
            }
        }
    }
    BusyIndicator { anchors.centerIn: parent; running: page.loading; visible: running }
    FormDialog { id: formDialog }
}
