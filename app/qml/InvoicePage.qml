import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// One invoice: revisions with their lines, what was claimed, approved and paid in each
// category, and the steps the signed-in user may take. A submitted revision is locked;
// changes are made in a new revision. The 15-day count starts at the first submission.
PageBase {
    id: page
    property int invoiceId: 0
    property var invoice: ({})
    property int shownRevision: -1                 // index into invoice.revisions
    title: invoice.invoiceNo || "Invoice"
    readonly property string status: invoice.status || ""
    readonly property var revisions: invoice.revisions || []
    readonly property var revision: shownRevision >= 0 && shownRevision < revisions.length ? revisions[shownRevision] : ({})
    readonly property var lastRevision: revisions.length ? revisions[revisions.length - 1] : ({})
    readonly property bool editable: !fromCache && Api.can("invoice.prepare") && shownRevision === revisions.length - 1 && revision.status === "DRAFT" && !revision.locked
    readonly property var categoryOrder: ["COMPONENT", "DEALER_MARGIN", "SERVICE", "TRAVEL", "FOOD", "ACCOMMODATION", "OTHER_EXPENSE", "TAX"]

    function show(data) { invoice = data.invoice; shownRevision = data.invoice.revisions.length - 1; Theme.changed("invoices") }
    function load() {
        loading = true
        Api.get("/api/invoices/" + invoiceId, function(ok, data, error, cached) {
            loading = false; failure = ok ? "" : error; fromCache = cached
            if (ok) { invoice = data.invoice; if (shownRevision < 0 || shownRevision >= data.invoice.revisions.length) shownRevision = data.invoice.revisions.length - 1 }
        })
    }
    function post(path, body, okText) { act("POST", "/api/invoices/" + invoiceId + path, body || {}, function(d) { if (d.invoice) show(d); else load() }, okText) }
    function ask(title, okText, path, required, okToast, extra, danger) {
        form.show({ title: title, okText: okText, danger: !!danger, fields: [{ key: "remarks", label: "Remarks", type: "area", required: required }],
            onOk: function(v) { if (extra) for (var k in extra) v[k] = extra[k]; post(path, v, okToast) } })
    }
    function chooseSap() {
        Api.call("GET", "/api/dealers", null, function(ok, data, error) {
            if (!ok) { Theme.error(error); return }
            var codes = []
            for (var i = 0; i < data.dealers.length; ++i)
                if (data.dealers[i].dealerId === invoice.dealerId)
                    for (var j = 0; j < data.dealers[i].sapCodes.length; ++j)
                        if (data.dealers[i].sapCodes[j].isActive) codes.push({ value: data.dealers[i].sapCodes[j].sapVendorCode, label: data.dealers[i].sapCodes[j].sapVendorCode, note: data.dealers[i].sapCodes[j].label || "" })
            var fields = [{ key: "dealerInvoiceRef", label: "Your own invoice number", type: "text", value: invoice.dealerInvoiceRef || "" }]
            if (!invoice.firstSubmittedAt) fields.unshift({ key: "sapVendorCode", label: "SAP vendor code for this invoice", type: "pick", options: codes, value: invoice.sapVendorCode || undefined, required: true })
            form.show({ title: "Invoice details", okText: "Save", fields: fields,
                onOk: function(v) { act("PUT", "/api/invoices/" + invoiceId, v, function(d) { if (d.invoice) show(d); else load() }, "Saved.") } })
        })
    }
    function addService() {
        form.show({ title: "Service charge", okText: "Add",
            fields: [{ key: "chargeType", label: "Kind", type: "pick", options: Theme.options(Api.meta.serviceChargeTypes), value: "REPAIR", required: true },
                     { key: "amount", label: "Amount before GST (₹)", type: "number", required: true },
                     { key: "gstPercent", label: "GST %", type: "number", value: 18, required: true },
                     { key: "hours", label: "Hours", type: "number" },
                     { key: "note", label: "What was done", type: "text" }],
            onOk: function(v) { v.gstRate = v.gstPercent / 100; delete v.gstPercent; post("/service-charges", v) } })
    }
    function addAllowance() {
        form.show({ title: "Travel, food, stay or other expense", okText: "Add",
            fields: [{ key: "category", label: "Kind", type: "pick", options: Theme.options(Api.meta.allowanceCategories), value: "TRAVEL", required: true },
                     { key: "amount", label: "Amount (₹)", type: "number", required: true },
                     { key: "km", label: "Kilometres (travel)", type: "number" },
                     { key: "expenseDate", label: "Date of the expense", type: "date" },
                     { key: "note", label: "Note", type: "text" }],
            onOk: function(v) { post("/allowances", v) } })
    }
    function approve() {
        var r = lastRevision
        var fields = [{ key: "i1", type: "info", label: "Untick a line to reject it. Parts and GST follow the price list; an amount lower than claimed needs a remark." }]
        for (var i = 0; i < (r.serviceCharges || []).length; ++i)
            fields.push({ key: "s" + r.serviceCharges[i].lineId, type: "check", value: true, label: Theme.label(r.serviceCharges[i].chargeType) + "  " + Theme.money(r.serviceCharges[i].amount) + (r.serviceCharges[i].note ? "  ·  " + r.serviceCharges[i].note : "") })
        for (var j = 0; j < (r.allowances || []).length; ++j)
            fields.push({ key: "a" + r.allowances[j].lineId, type: "check", value: true, label: Theme.label(r.allowances[j].category) + "  " + Theme.money(r.allowances[j].amount) + (r.allowances[j].km ? "  ·  " + r.allowances[j].km + " km" : "") + (r.allowances[j].note ? "  ·  " + r.allowances[j].note : "") })
        fields.push({ key: "SERVICE", type: "number", label: "Approve a lower service total (₹), if any" })
        fields.push({ key: "TRAVEL", type: "number", label: "Approve a lower travel total (₹), if any" })
        fields.push({ key: "remarks", type: "area", label: "Remarks" })
        form.show({ title: "Approve " + invoice.invoiceNo, okText: "Approve", fields: fields,
            onOk: function(v) {
                var body = { rejectServiceChargeIds: [], rejectAllowanceIds: [], amounts: {} }
                for (var i = 0; i < (r.serviceCharges || []).length; ++i) if (!v["s" + r.serviceCharges[i].lineId]) body.rejectServiceChargeIds.push(r.serviceCharges[i].lineId)
                for (var j = 0; j < (r.allowances || []).length; ++j) if (!v["a" + r.allowances[j].lineId]) body.rejectAllowanceIds.push(r.allowances[j].lineId)
                if (v.SERVICE !== undefined) body.amounts.SERVICE = v.SERVICE
                if (v.TRAVEL !== undefined) body.amounts.TRAVEL = v.TRAVEL
                if (v.remarks) body.remarks = v.remarks
                post("/approve", body, "Invoice approved.")
            } })
    }
    function pay() {
        var open = []
        for (var i = 0; i < (invoice.categories || []).length; ++i)
            if (invoice.categories[i].outstanding > 0) open.push({ value: invoice.categories[i].category, label: Theme.label(invoice.categories[i].category), note: "open " + Theme.money(invoice.categories[i].outstanding) })
        if (open.length === 0) { Theme.error("Nothing is open on this invoice."); return }
        form.show({ title: "Record a payment", okText: "Record",
            fields: [{ key: "category", label: "Category", type: "pick", options: open, value: open[0].value, required: true },
                     { key: "amount", label: "Amount (₹); leave empty to pay the whole open amount", type: "number" },
                     { key: "paidOn", label: "Payment date", type: "date", value: Api.today(), required: true },
                     { key: "utr", label: "UTR number", type: "text", required: true },
                     { key: "farmsRef", label: "FARMS reference", type: "text" },
                     { key: "poNo", label: "PO number", type: "text" },
                     { key: "remarks", label: "Remarks", type: "text" }],
            onOk: function(v) {
                if (v.amount === undefined) for (var i = 0; i < invoice.categories.length; ++i) if (invoice.categories[i].category === v.category) v.amount = invoice.categories[i].outstanding
                post("/payments", v, "Payment recorded.")
            } })
    }
    function correct() {
        var paid = []
        for (var i = 0; i < (invoice.categories || []).length; ++i)
            if (invoice.categories[i].paid > 0) paid.push({ value: invoice.categories[i].category, label: Theme.label(invoice.categories[i].category), note: "paid " + Theme.money(invoice.categories[i].paid) })
        form.show({ title: "Reverse a payment", okText: "Reverse", danger: true, text: "A payment is never edited. A reversal is recorded beside it.",
            fields: [{ key: "category", label: "Category", type: "pick", options: paid, required: true },
                     { key: "amount", label: "Amount to take back (₹)", type: "number", required: true },
                     { key: "paidOn", label: "Date", type: "date", value: Api.today(), required: true },
                     { key: "remarks", label: "Reason", type: "text", required: true }],
            onOk: function(v) { v.kind = "REVERSAL"; v.amount = -Math.abs(v.amount); post("/payments", v, "Reversal recorded.") } })
    }

    // ---- summary ------------------------------------------------------------------------
    Card {
        RowLayout {
            Layout.fillWidth: true
            Text { text: page.invoice.invoiceNo || ""; color: Theme.navy; font.pixelSize: 19; font.bold: true; Layout.fillWidth: true }
            Badge { text: Theme.label(page.status); tone: Theme.statusColor(page.status) }
        }
        Rectangle {
            visible: !!page.invoice.firstSubmittedAt && !!page.invoice.sla
            Layout.fillWidth: true
            implicitHeight: slaText.implicitHeight + 22; radius: 8
            readonly property color tone: Theme.bandColor(page.invoice.sla ? page.invoice.sla.band : "")
            color: Qt.rgba(tone.r, tone.g, tone.b, 0.13)
            Text {
                id: slaText
                anchors.centerIn: parent
                width: parent.width - 20
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                text: page.invoice.sla ? "Day " + page.invoice.sla.ageDays + " of " + page.invoice.sla.targetDays + (page.invoice.sla.running ? "" : "  ·  clock stopped") + "  ·  submitted " + Theme.fmtDate(page.invoice.firstSubmittedAt) : ""
                color: parent.tone; font.pixelSize: 14; font.bold: true
            }
        }
        KeyValue { label: "Dealer"; value: page.invoice.dealerName || "" }
        KeyValue { label: "Crash"; value: (page.invoice.crashNo || "") + (page.invoice.serialNo ? "  ·  " + page.invoice.serialNo : "") + (page.invoice.customerName ? "  ·  " + page.invoice.customerName : "") }
        KeyValue { label: "Billed to"; value: page.invoice.billTo ? Theme.label(page.invoice.billTo) + (page.invoice.warrantyBasis ? "  (" + Theme.label(page.invoice.warrantyBasis) + ")" : "") : "" }
        KeyValue { label: "SAP vendor code"; value: page.invoice.sapVendorCode || (page.invoice.invoiceNo ? "not chosen yet" : "") }
        KeyValue { label: "Dealer invoice no."; value: page.invoice.dealerInvoiceRef || "" }
        Btn { visible: !page.fromCache && Api.can("invoice.prepare") && (page.status === "DRAFT" || page.status === "CLARIFICATION_REQUIRED"); text: "SAP code and invoice number"; flat: true; onClicked: page.chooseSap() }
    }

    // ---- next steps ------------------------------------------------------------------------
    Card {
        title: "Next step"
        visible: !page.fromCache && stepFlow.implicitHeight > 0
        Flow {
            id: stepFlow
            Layout.fillWidth: true
            spacing: 8
            Btn { visible: Api.can("invoice.prepare") && page.lastRevision.status === "DRAFT"; text: "Submit to Dhaksha"; highlighted: true
                     onClicked: page.form.show({ title: "Submit " + page.invoice.invoiceNo + "?", okText: "Submit",
                         text: page.invoice.firstSubmittedAt ? "This revision is locked after you submit it." : "The lines are locked after you submit, and the 15-day count starts now.",
                         onOk: function() { page.post("/submit", {}, "Invoice submitted.") } }) }
            Btn { visible: Api.can("invoice.prepare") && page.status === "CLARIFICATION_REQUIRED" && page.lastRevision.status !== "DRAFT"; text: "Change the invoice (new revision)"; highlighted: true
                     onClicked: page.form.show({ title: "New revision", okText: "Start", fields: [{ key: "reason", label: "What is being corrected", type: "text", required: true }], onOk: function(v) { page.post("/revisions", v) } }) }
            Btn { visible: Api.can("invoice.prepare") && page.status === "CLARIFICATION_REQUIRED" && page.lastRevision.status !== "DRAFT"; text: "Answer without changing"
                     onClicked: page.ask("Answer the clarification", "Send", "/answer", true, "Answer sent.") }
            Btn { visible: Api.can("invoice.prepare") && page.status === "APPROVED"; text: "Extra work (supplementary revision)"
                     onClicked: page.form.show({ title: "Supplementary revision", okText: "Start", text: "Use this for work that came up after approval. Only the difference is approved and paid.",
                         fields: [{ key: "reason", label: "What was added", type: "text", required: true }], onOk: function(v) { page.post("/revisions", v) } }) }
            Btn { visible: Api.can("invoice.verify") && page.status === "SUBMITTED"; text: "Take up for verification"; highlighted: true; onClicked: page.post("/start-verification", {}, "Verification started.") }
            Btn { visible: Api.can("invoice.verify") && page.status === "VERIFICATION_PENDING"; text: "Technically verified"; highlighted: true; onClicked: page.ask("Technical verification", "Verified", "/verify", false, "Verified. Finance can approve now.") }
            Btn { visible: Api.can("invoice.verify") && page.status === "VERIFICATION_PENDING"; text: "Ask the dealer"; onClicked: page.ask("Ask for a clarification", "Send", "/clarify", true, "Sent to the dealer. The day count keeps running.") }
            Btn { visible: Api.can("invoice.approve") && page.status === "VERIFICATION_PENDING"; text: "Approve"; highlighted: true; onClicked: page.approve() }
            Btn { visible: Api.can("invoice.approve") && page.status === "VERIFICATION_PENDING"; text: "Reject"; onClicked: page.ask("Reject the invoice", "Reject", "/reject", true, "Invoice rejected.", null, true) }
            Btn { visible: Api.can("invoice.verify") && page.status === "VERIFICATION_PENDING"; text: "Block"; flat: true; onClicked: page.ask("Block the invoice", "Block", "/block", true, "Invoice blocked.", null, true) }
            Btn { visible: Api.can("invoice.verify") && page.status === "BLOCKED"; text: "Unblock"; highlighted: true; onClicked: page.ask("Unblock the invoice", "Unblock", "/block", false, "Invoice unblocked.", { unblock: true }) }
            Btn { visible: Api.can("payment.record") && page.status === "APPROVED"; text: "Payment started (FARMS / PO)"; onClicked: page.ask("Payment started", "Mark", "/payment-processing", false, "Marked as in payment.") }
            Btn { visible: Api.can("payment.record") && ["APPROVED", "PAYMENT_PROCESSING", "PARTIALLY_PAID"].indexOf(page.status) >= 0; text: "Record a payment"; highlighted: true; onClicked: page.pay() }
            Btn { visible: Api.can("payment.record") && ["PARTIALLY_PAID", "FULLY_PAID"].indexOf(page.status) >= 0; text: "Reverse a payment"; flat: true; onClicked: page.correct() }
        }
    }

    // ---- amounts per category -------------------------------------------------------------------
    Card {
        title: "Amounts"
        GridLayout {
            Layout.fillWidth: true
            columns: 4
            columnSpacing: 10; rowSpacing: 5
            Text { text: ""; Layout.fillWidth: true }
            Text { text: "Claimed"; color: Theme.muted; font.pixelSize: 12; Layout.alignment: Qt.AlignRight }
            Text { text: "Approved"; color: Theme.muted; font.pixelSize: 12; Layout.alignment: Qt.AlignRight }
            Text { text: "Paid"; color: Theme.muted; font.pixelSize: 12; Layout.alignment: Qt.AlignRight }
            Repeater {
                model: page.categoryOrder.length * 4
                delegate: Text {
                    required property int index
                    readonly property string cat: page.categoryOrder[Math.floor(index / 4)]
                    readonly property var settled: { var c = page.invoice.categories || []; for (var i = 0; i < c.length; ++i) if (c[i].category === cat) return c[i]; return { approved: 0, paid: 0 } }
                    readonly property real claimed: (page.lastRevision.claimed || {})[cat] || 0
                    visible: claimed !== 0 || settled.approved !== 0 || settled.paid !== 0
                    text: index % 4 === 0 ? Theme.label(cat) : Theme.money(index % 4 === 1 ? claimed : index % 4 === 2 ? settled.approved : settled.paid)
                    color: Theme.text; font.pixelSize: 13
                    Layout.fillWidth: index % 4 === 0
                    Layout.alignment: index % 4 === 0 ? Qt.AlignLeft : Qt.AlignRight
                    elide: Text.ElideRight
                }
            }
            Text { text: "Total"; color: Theme.text; font.pixelSize: 14; font.bold: true; Layout.fillWidth: true }
            Text { text: Theme.money((page.lastRevision.claimed || {}).total || 0); color: Theme.text; font.pixelSize: 14; font.bold: true; Layout.alignment: Qt.AlignRight }
            Text { text: Theme.money((page.invoice.categories || []).reduce(function(s, c) { return s + c.approved }, 0)); color: Theme.text; font.pixelSize: 14; font.bold: true; Layout.alignment: Qt.AlignRight }
            Text { text: Theme.money((page.invoice.categories || []).reduce(function(s, c) { return s + c.paid }, 0)); color: Theme.text; font.pixelSize: 14; font.bold: true; Layout.alignment: Qt.AlignRight }
        }
        Text { text: "Claimed is the latest revision. Approved and paid are totals over all revisions."; color: Theme.muted; font.pixelSize: 11; Layout.fillWidth: true; wrapMode: Text.Wrap }
    }

    // ---- lines of one revision ---------------------------------------------------------------------
    Card {
        title: "Lines"
        Flow {
            Layout.fillWidth: true
            spacing: 6
            visible: page.revisions.length > 1
            Repeater {
                model: page.revisions
                delegate: Btn {
                    required property var modelData
                    required property int index
                    text: "V" + modelData.revisionNo + "  " + Theme.label(modelData.kind)
                    flat: page.shownRevision !== index
                    highlighted: page.shownRevision === index
                    onClicked: page.shownRevision = index
                }
            }
        }
        RowLayout {
            Layout.fillWidth: true
            Badge { text: "V" + (page.revision.revisionNo || 1) + "  ·  " + Theme.label(page.revision.status || ""); tone: Theme.statusColor(page.revision.status || "") }
            Badge { visible: !!page.revision.locked; text: "Locked"; tone: Theme.muted }
            Text { visible: !!page.revision.reason; text: page.revision.reason || ""; color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; elide: Text.ElideRight }
        }
        Text { text: "Parts"; color: Theme.muted; font.pixelSize: 12; font.bold: true }
        Text { visible: (page.revision.components || []).length === 0; text: "No parts. Parts are added on the crash, from your stock."; color: Theme.muted; font.pixelSize: 13; Layout.fillWidth: true; wrapMode: Text.Wrap }
        Repeater {
            model: page.revision.components || []
            delegate: ColumnLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: 1
                RowLayout {
                    Layout.fillWidth: true
                    Text { text: modelData.materialCode + "  " + modelData.description + "  × " + Theme.qty(modelData.qty); color: Theme.text; font.pixelSize: 14; Layout.fillWidth: true; wrapMode: Text.Wrap }
                    Text { text: Theme.money(modelData.componentAmt + modelData.dealerMarginAmt + modelData.gstAmt); color: Theme.text; font.pixelSize: 14; font.bold: true }
                }
                Text {
                    text: "Dealer price " + Theme.money(modelData.componentAmt) + "  ·  margin " + Theme.percent(modelData.dealerMarginPct) + " " + Theme.money(modelData.dealerMarginAmt) + "  ·  GST " + Theme.percent(modelData.gstRate) + " " + Theme.money(modelData.gstAmt)
                          + (modelData.stockStatus !== "CONSUMED" ? "  ·  " + Theme.label(modelData.stockStatus) + ", not fitted yet" : "") + (modelData.isSupplementary ? "  ·  added later" : "")
                    color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.Wrap
                }
            }
        }
        Text { text: "Service charges"; color: Theme.muted; font.pixelSize: 12; font.bold: true; Layout.topMargin: 6 }
        Repeater {
            model: page.revision.serviceCharges || []
            delegate: RowLayout {
                required property var modelData
                Layout.fillWidth: true
                Text { text: Theme.label(modelData.chargeType) + (modelData.note ? "  ·  " + modelData.note : "") + (modelData.hours ? "  ·  " + modelData.hours + " h" : "") + "  ·  GST " + Theme.percent(modelData.gstRate); color: Theme.text; font.pixelSize: 14; Layout.fillWidth: true; wrapMode: Text.Wrap }
                Badge { visible: modelData.decision === "REJECT"; text: "Rejected"; tone: Theme.bad }
                Text { text: Theme.money(modelData.amount); color: Theme.text; font.pixelSize: 14; font.bold: true }
                ToolButton { visible: page.editable; text: "✕"; onClicked: page.act("DELETE", "/api/invoices/" + page.invoiceId + "/service-charges/" + modelData.lineId, null, function() { page.load() }) }
            }
        }
        Btn { visible: page.editable; text: "Add a service charge"; flat: true; onClicked: page.addService() }
        Text { text: "Travel, food, stay, other"; color: Theme.muted; font.pixelSize: 12; font.bold: true; Layout.topMargin: 6 }
        Repeater {
            model: page.revision.allowances || []
            delegate: RowLayout {
                required property var modelData
                Layout.fillWidth: true
                Text { text: Theme.label(modelData.category) + (modelData.km ? "  ·  " + modelData.km + " km" : "") + (modelData.expenseDate ? "  ·  " + Theme.fmtDate(modelData.expenseDate) : "") + (modelData.note ? "  ·  " + modelData.note : ""); color: Theme.text; font.pixelSize: 14; Layout.fillWidth: true; wrapMode: Text.Wrap }
                Badge { visible: modelData.decision === "REJECT"; text: "Rejected"; tone: Theme.bad }
                Text { text: Theme.money(modelData.amount); color: Theme.text; font.pixelSize: 14; font.bold: true }
                ToolButton { visible: page.editable; text: "✕"; onClicked: page.act("DELETE", "/api/invoices/" + page.invoiceId + "/allowances/" + modelData.lineId, null, function() { page.load() }) }
            }
        }
        Btn { visible: page.editable; text: "Add travel, food, stay or other"; flat: true; onClicked: page.addAllowance() }
    }

    // ---- payments ------------------------------------------------------------------------------------
    Card {
        visible: (page.invoice.payments || []).length > 0
        title: "Payments"
        Repeater {
            model: page.invoice.payments || []
            delegate: ColumnLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: 1
                RowLayout {
                    Layout.fillWidth: true
                    Text { text: (modelData.paymentNo || "") + "  ·  " + Theme.label(modelData.category); color: Theme.text; font.pixelSize: 14; Layout.fillWidth: true; wrapMode: Text.Wrap }
                    Badge { visible: modelData.kind !== "PAYMENT"; text: Theme.label(modelData.kind); tone: Theme.bad }
                    Text { text: Theme.money(modelData.amount); color: modelData.amount < 0 ? Theme.bad : Theme.text; font.pixelSize: 14; font.bold: true }
                }
                Text { text: [Theme.fmtDate(modelData.paidOn), modelData.utr ? "UTR " + modelData.utr : "", modelData.farmsRef ? "FARMS " + modelData.farmsRef : "", modelData.poNo ? "PO " + modelData.poNo : "", modelData.remarks].filter(function(x) { return !!x }).join("  ·  ")
                       color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.Wrap }
            }
        }
    }

    // ---- trail -----------------------------------------------------------------------------------------
    Card {
        visible: (page.invoice.approvals || []).length > 0
        title: "Who did what"
        Repeater {
            model: (page.invoice.approvals || []).filter(function(a) { return a.entityType !== "SERVICE_CHARGE" && a.entityType !== "ALLOWANCE" }).reverse()
            delegate: ColumnLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: 0
                Text { text: Theme.label(modelData.action) + (modelData.entityType === "INVOICE_REVISION_TECHNICAL" ? " (technical)" : ""); color: Theme.text; font.pixelSize: 14; font.bold: true }
                Text { text: Theme.fmtDateTime(modelData.actedAt) + "  ·  " + (modelData.actorName || ""); color: Theme.muted; font.pixelSize: 12 }
                Text { visible: !!modelData.remarks; text: modelData.remarks || ""; color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true; wrapMode: Text.Wrap }
            }
        }
    }
    Btn { visible: !!page.invoice.crashId; flat: true; text: "Open the crash " + (page.invoice.crashNo || ""); onClicked: Theme.open("CrashPage", { crashId: page.invoice.crashId }) }
}
