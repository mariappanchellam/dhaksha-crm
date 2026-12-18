import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// A dealer lists the parts it needs from Chennai, for one crash or for its stock.
PageBase {
    id: page
    property int crashId: 0
    property string crashNo
    property var components: []
    title: "New parts request"
    function load() {
        Api.get("/api/components", function(ok, data) {
            if (!ok) return
            var out = []
            for (var i = 0; i < data.components.length; ++i)
                out.push({ value: data.components[i].componentId, label: data.components[i].materialCode + "  " + data.components[i].description })
            components = out
        })
    }
    function save(submit) {
        if (items.lines.length === 0) { Theme.error("Add at least one part."); return }
        var body = { submit: submit, lines: items.lines.map(function(l) { return { componentId: l.componentId, qty: l.qty } }) }
        if (crashId > 0) body.crashId = crashId
        act("POST", "/api/parts-requests", body, function(d) {
            Theme.notify("Request " + d.partsRequest.requestNo + (submit ? " sent to Chennai." : " saved as a draft."))
            var view = page.StackView.view
            if (view && view.depth > 1) { view.pop(); if (view.currentItem && view.currentItem.load) view.currentItem.load() }
        })
    }
    Card {
        title: page.crashId > 0 ? "Parts for crash " + page.crashNo : "Parts for your stock"
        LinesEditor { id: items; components: page.components }
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: 10
        Btn { Layout.fillWidth: true; implicitHeight: 52; text: "Save as draft"; onClicked: page.save(false) }
        Btn { Layout.fillWidth: true; implicitHeight: 52; highlighted: true; text: "Send to Chennai"; onClicked: page.save(true) }
    }
}
