import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Parts a dealer asks Chennai for; Chennai approves and dispatches them here.
ListPage {
    id: page
    title: "Parts requests"
    searchHint: "Search request number, dealer, crash"
    emptyText: "No parts requests"
    chips: [{ key: "OPEN", label: "Open" }, { key: "ALL", label: "All" }]
    // The same request reads differently on each side: the dealer has "Submitted" it,
    // for Dhaksha (Chennai) it is "Pending" until somebody approves or rejects it.
    function statusText(status) { return status === "SUBMITTED" && Api.party === "CHENNAI" ? "Pending" : Theme.label(status) }
    property int newForCrashId: 0          // opened from a crash: start a request for it straight away
    property string newForCrashNo
    filter: function(row, text, chip) {
        if (chip === "OPEN" && ["RECEIVED", "CANCELLED", "REJECTED"].indexOf(row.status) >= 0) return false
        return Theme.matches(text, [row.requestNo, row.dealerName || "", row.crashNo || "", page.statusText(row.status)])
    }
    function load() {
        loading = true
        Api.get("/api/parts-requests", function(ok, data, error, cached) {
            loading = false; failure = ok ? "" : error; fromCache = cached
            if (ok) rows = data.partsRequests
        })
        if (newForCrashId > 0) {
            var id = newForCrashId, no = newForCrashNo
            newForCrashId = 0
            Theme.open("NewPartsRequestPage", { crashId: id, crashNo: no })
        }
    }
    function decide(r, approve) {
        form.show({ title: (approve ? "Approve " : "Reject ") + r.requestNo, okText: approve ? "Approve" : "Reject", danger: !approve,
            fields: [{ key: "remarks", label: "Remarks", type: "text", required: !approve }],
            onOk: function(v) { v.approve = approve; act("POST", "/api/parts-requests/" + r.partsRequestId + "/decision", v, null, approve ? "Request approved." : "Request rejected.") } })
    }
    function dispatch(r) {
        Api.call("GET", "/api/warehouses", null, function(ok, w, error) {
            if (!ok) { Theme.error(error); return }
            var from = [], to = []
            for (var i = 0; i < w.warehouses.length; ++i) {
                var x = w.warehouses[i]
                if (!x.isActive) continue
                if (x.owner === "CHENNAI") from.push({ value: x.warehouseId, label: x.name, note: x.warehouseCode })
                else if (x.dealerId === r.dealerId) to.push({ value: x.warehouseId, label: x.name, note: x.warehouseCode })
            }
            if (to.length === 0) { Theme.error("This dealer has no store yet. Add one under Masters first."); return }
            var fields = [{ key: "fromWarehouseId", label: "From store", type: "pick", options: from, value: from.length === 1 ? from[0].value : undefined, required: true },
                          { key: "toWarehouseId", label: "To the dealer's store", type: "pick", options: to, value: to.length === 1 ? to[0].value : undefined, required: true },
                          { key: "toOwnership", label: "The dealer receives it as", type: "pick", options: Theme.options(Api.meta.stockOwnerships), value: "DEALER_OWNED", required: true }]
            for (var j = 0; j < r.lines.length; ++j) {
                var left = r.lines[j].qtyRequested - r.lines[j].qtyDispatched
                if (left > 0) fields.push({ key: "q" + r.lines[j].componentId, label: r.lines[j].materialCode + "  " + r.lines[j].description + "  (asked " + Theme.qty(r.lines[j].qtyRequested) + ", still to send " + Theme.qty(left) + ")", type: "number", value: left })
            }
            fields.push({ key: "sapDocumentNo", label: "SAP document number", type: "text" })
            fields.push({ key: "courier", label: "Courier", type: "text" })
            fields.push({ key: "trackingNo", label: "Tracking number", type: "text" })
            form.show({ title: "Dispatch " + r.requestNo, okText: "Dispatch", fields: fields,
                onOk: function(v) {
                    var body = { partsRequestId: r.partsRequestId, lines: [] }
                    for (var k in v) {
                        if (k.charAt(0) === "q" && !isNaN(Number(k.substring(1)))) { if (v[k] > 0) body.lines.push({ componentId: Number(k.substring(1)), qty: v[k] }) }
                        else body[k] = v[k]
                    }
                    if (body.lines.length === 0) { Theme.error("Enter a quantity for at least one part."); return }
                    act("POST", "/api/transfers", body, null, "Dispatched. The dealer confirms the receipt.")
                } })
        })
    }
    // The super admin raises Dhaksha's tax invoice for the bought parts that were dispatched on the request.
    function raiseInvoice(r) {
        Api.call("GET", "/api/parts-requests/" + r.partsRequestId + "/invoice-preview", null, function(ok, pv, error) {
            if (!ok) { Theme.error(error); return }
            var needDealer = false, other = []
            for (var i = 0; i < pv.problems.length; ++i) {
                if (pv.problems[i].indexOf("dealer's GSTIN") >= 0 || pv.problems[i].indexOf("dealer's address") >= 0) needDealer = true
                else other.push(pv.problems[i])
            }
            if (other.length > 0) { Theme.error(other.join("  ")); return }
            var lines = []
            for (var j = 0; j < pv.lines.length; ++j)
                lines.push(pv.lines[j].materialCode + "  " + pv.lines[j].description + ":  " + Theme.qty(pv.lines[j].qty) + " × " + Theme.money(pv.lines[j].unitPrice) + " + GST " + Theme.percent(pv.lines[j].gstRate) + " = " + Theme.money(pv.lines[j].lineTotal))
            lines.push("Taxable value " + Theme.money(pv.taxableTotal) + ",  " + (pv.interState ? "IGST " + Theme.money(pv.igst) : "CGST " + Theme.money(pv.cgst) + " + SGST " + Theme.money(pv.sgst)) + ",  total " + Theme.money(pv.total))
            lines.push("Billed to " + pv.buyer.legalName + " at dealer price. Once raised, the invoice is not edited; it can be cancelled while nothing is paid.")
            var fields = []
            if (needDealer) {
                lines.push("The dealer's GSTIN and address are needed on a tax invoice; they are saved with the dealer.")
                fields.push({ key: "dealerGstin", label: "Dealer's GSTIN (15 characters)", required: true, value: pv.buyer.gstin })
                fields.push({ key: "dealerAddress", label: "Dealer's address", type: "area", required: true, value: pv.buyer.address })
            }
            form.show({ title: "Raise the tax invoice for " + r.requestNo + "?", text: lines.join("\n"), okText: "Raise invoice", fields: fields,
                onOk: function(v) {
                    act("POST", "/api/parts-requests/" + r.partsRequestId + "/invoice", v, function(data) {
                        page.load()
                        Theme.open("PartsInvoicePage", { partsInvoiceId: data.partsInvoice.partsInvoiceId })
                    }, "Invoice raised.")
                } })
        })
    }
    actions: Btn { visible: Api.can("inventory.request") && Api.party === "DEALER"; text: "New request"; highlighted: true; onClicked: Theme.open("NewPartsRequestPage", {}) }
    delegate: Card {
        id: row
        required property var modelData
        width: ListView.view.width
        spacing: 4
        RowLayout {
            Layout.fillWidth: true
            Text { text: row.modelData.requestNo; color: Theme.navy; font.pixelSize: 15; font.bold: true; Layout.fillWidth: true }
            // (worked out here, not through the page: a card can outlive its page for a moment when signing out)
            Badge { text: row.modelData.status === "SUBMITTED" && Api.party === "CHENNAI" ? "Pending" : Theme.label(row.modelData.status); tone: Theme.statusColor(row.modelData.status) }
        }
        Text {
            text: (row.modelData.dealerName || "") + (row.modelData.crashNo ? "  ·  " + row.modelData.crashNo : "") + "  ·  " + Theme.fmtDateTime(row.modelData.createdAt) + "  ·  " + (row.modelData.requestedByName || "")
            color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.Wrap
        }
        Repeater {
            model: row.modelData.lines || []
            delegate: RowLayout {
                required property var modelData
                Layout.fillWidth: true
                Text { text: modelData.materialCode + "  " + modelData.description; color: Theme.text; font.pixelSize: 14; Layout.fillWidth: true; wrapMode: Text.Wrap }
                Text { text: "asked " + Theme.qty(modelData.qtyRequested) + (modelData.qtyDispatched > 0 ? "  ·  sent " + Theme.qty(modelData.qtyDispatched) : "") + (modelData.qtyReceived > 0 ? "  ·  received " + Theme.qty(modelData.qtyReceived) : ""); color: Theme.text; font.pixelSize: 13 }
            }
        }
        Flow {
            Layout.fillWidth: true
            spacing: 8
            visible: !page.fromCache
            Btn { visible: Api.can("inventory.request") && row.modelData.status === "DRAFT"; text: "Send to Chennai"; highlighted: true
                     onClicked: page.act("POST", "/api/parts-requests/" + row.modelData.partsRequestId + "/submit", {}, null, "Request sent.") }
            Btn { visible: Api.can("inventory.dispatch") && row.modelData.status === "SUBMITTED"; text: "Approve"; highlighted: true; onClicked: page.decide(row.modelData, true) }
            Btn { visible: Api.can("inventory.dispatch") && row.modelData.status === "SUBMITTED"; text: "Reject"; onClicked: page.decide(row.modelData, false) }
            Btn { visible: Api.can("inventory.dispatch") && (row.modelData.status === "APPROVED" || row.modelData.status === "PARTIALLY_DISPATCHED"); text: "Dispatch"; highlighted: true; onClicked: page.dispatch(row.modelData) }
            Btn { objectName: "raiseInvoice"; visible: Api.can("parts_invoice.raise") && ["PARTIALLY_DISPATCHED", "DISPATCHED", "RECEIVED"].indexOf(row.modelData.status) >= 0
                  text: "Raise invoice"; highlighted: true; onClicked: page.raiseInvoice(row.modelData) }
            Repeater {
                model: (Api.can("parts_invoice.view_all") || Api.can("parts_invoice.view_own") || Api.can("parts_invoice.raise")) ? (row.modelData.partsInvoices || []) : []
                delegate: Btn { required property var modelData; text: "Invoice " + modelData.invoiceNo; flat: true
                                onClicked: Theme.open("PartsInvoicePage", { partsInvoiceId: modelData.partsInvoiceId }) }
            }
            Btn { visible: Api.can("inventory.request") && Api.party === "DEALER" && ["DRAFT", "SUBMITTED", "APPROVED"].indexOf(row.modelData.status) >= 0; text: "Cancel request"; flat: true
                     onClicked: page.form.show({ title: "Cancel " + row.modelData.requestNo + "?", okText: "Cancel request", danger: true, fields: [{ key: "remarks", label: "Reason", type: "text" }],
                         onOk: function(v) { page.act("POST", "/api/parts-requests/" + row.modelData.partsRequestId + "/cancel", v, null, "Request cancelled.") } }) }
        }
    }
}
