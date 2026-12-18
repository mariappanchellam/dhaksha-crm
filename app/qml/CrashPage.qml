import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// One crash: what happened, where it stands, and the next steps the signed-in
// user may take. Every step is checked again by the server.
PageBase {
    id: page
    property int crashId: 0
    property var crash: ({})
    property var parts: []
    property bool partsEditable: false
    title: crash.crashNo || "Crash"
    readonly property string status: crash.status || ""
    readonly property bool canSeeInvoices: Api.can("invoice.prepare") || Api.can("invoice.verify") || Api.can("invoice.approve") || Api.can("payment.record") || Api.can("payment.view_own") || Api.can("report.view")

    // Steps along the state diagram that carry no data of their own.
    readonly property var steps: [
        { from: "REPORTED", to: "ACKNOWLEDGED", need: ["crash.assign"], label: "Acknowledge" },
        { from: "REPAIR_APPROVED", to: "PARTS_REQUESTED", need: ["crash.update_repair"], label: "Waiting for parts" },
        { from: "REPAIR_APPROVED", to: "REPAIR_IN_PROGRESS", need: ["crash.update_repair"], label: "Start the repair" },
        { from: "PARTS_REQUESTED", to: "PARTS_AVAILABLE", need: ["crash.update_repair", "inventory.dispatch"], label: "Parts have arrived" },
        { from: "PARTS_AVAILABLE", to: "REPAIR_IN_PROGRESS", need: ["crash.update_repair"], label: "Start the repair" },
        { from: "REPAIR_IN_PROGRESS", to: "REPAIR_COMPLETED", need: ["crash.update_repair"], label: "Repair completed" },
        { from: "REPAIR_COMPLETED", to: "CUSTOMER_HANDOVER", need: ["crash.update_repair"], label: "Handed over to the customer" },
        { from: "CUSTOMER_HANDOVER", to: "QC_PENDING", need: ["crash.update_repair"], label: "Send for QC" },
        { from: "QC_PENDING", to: "CLOSED", need: ["crash.qc"], label: "QC passed: close", qc: true },
        { from: "QC_PENDING", to: "REPAIR_IN_PROGRESS", need: ["crash.qc"], label: "QC failed: back to repair", remarks: true, danger: true },
        { from: "DEALER_ASSIGNED", to: "BLOCKED", need: ["crash.update_repair", "crash.assign"], label: "Block", remarks: true, danger: true },
        { from: "REPAIR_IN_PROGRESS", to: "BLOCKED", need: ["crash.update_repair", "crash.assign"], label: "Block", remarks: true, danger: true },
        { from: "BLOCKED", to: "DEALER_ASSIGNED", need: ["crash.assign"], label: "Unblock" }
    ]
    readonly property var possibleSteps: steps.filter(function(s) {
        if (s.from !== status) return false
        for (var i = 0; i < s.need.length; ++i) if (Api.can(s.need[i])) return true
        return false
    })

    function load() {
        loading = true
        Api.get("/api/crashes/" + crashId, function(ok, data, error, cached) {
            loading = false; failure = ok ? "" : error; fromCache = cached
            if (ok) crash = data.crash
        })
        if (Api.can("inventory.consume"))
            Api.get("/api/crashes/" + crashId + "/parts", function(ok, data) { if (ok) { parts = data.parts; partsEditable = data.editable } })
    }
    function changed(text) { Theme.changed("crashes"); if (text) Theme.notify(text); load() }
    function step(s) {
        var fields = []
        if (s.qc) fields.push({ key: "qcCategory", label: "QC category", type: "pick", options: Api.meta.qcCategories || [], required: true })
        if (s.qc) fields.push({ key: "qcRemarks", label: "QC remarks", type: "area" })
        if (s.remarks) fields.push({ key: "remarks", label: "Reason", type: "area", required: true })
        form.show({ title: s.label, text: fields.length ? "" : "Move " + crash.crashNo + " to “" + Theme.label(s.to) + "”?", fields: fields, okText: s.label, danger: !!s.danger,
            onOk: function(v) { v.to = s.to; v.rowVersion = crash.rowVersion; act("POST", "/api/crashes/" + crashId + "/status", v, function() { changed() }) } })
    }
    function assign() {
        Api.call("GET", "/api/dealers", null, function(ok, data, error) {
            if (!ok) { Theme.error(error); return }
            var options = []
            for (var i = 0; i < data.dealers.length; ++i)
                if (data.dealers[i].status === "ACTIVE" && data.dealers[i].isAuthorized)
                    options.push({ value: data.dealers[i].dealerId, label: data.dealers[i].legalName, note: data.dealers[i].dealerCode + (data.dealers[i].address ? "  ·  " + data.dealers[i].address : "") })
            form.show({ title: crash.assignedDealerId ? "Assign another dealer" : "Assign a dealer", okText: "Assign",
                fields: [{ key: "dealerId", label: "Authorised dealer", type: "pick", options: options, value: crash.assignedDealerId || undefined, required: true },
                         { key: "reason", label: "Reason", type: "text", hint: "for example: nearest dealer" }],
                onOk: function(v) { act("POST", "/api/crashes/" + crashId + "/assign", v, function() { changed("Dealer assigned.") }) } })
        })
    }
    function duplicate() {
        var options = []
        for (var i = 0; i < (crash.possibleDuplicates || []).length; ++i)
            options.push({ value: crash.possibleDuplicates[i].crashId, label: crash.possibleDuplicates[i].crashNo, note: Theme.fmtDateTime(crash.possibleDuplicates[i].crashAt) + "  ·  " + Theme.label(crash.possibleDuplicates[i].status) })
        form.show({ title: "Mark as a duplicate", okText: "Mark duplicate", danger: true,
            text: options.length ? "Which earlier report is this the same crash as?" : "No other report of this drone within a day was found.",
            fields: options.length ? [{ key: "duplicateOfCrashId", label: "Earlier report", type: "pick", options: options, required: true }, { key: "remarks", label: "Remarks", type: "text" }] : [],
            onOk: function(v) { if (v.duplicateOfCrashId) act("POST", "/api/crashes/" + crashId + "/duplicate", v, function() { changed("Marked as duplicate.") }) } })
    }
    function decide(approve) {
        form.show({ title: approve ? "Approve the repair" : "Reject the repair", okText: approve ? "Approve" : "Reject", danger: !approve,
            fields: [{ key: "remarks", label: "Remarks", type: "area", required: !approve }],
            onOk: function(v) { v.approve = approve; act("POST", "/api/crashes/" + crashId + "/repair-decision", v, function() { changed(approve ? "Repair approved." : "Repair rejected.") }) } })
    }
    function classify() {
        form.show({ title: "Classification", okText: "Save",
            fields: [{ key: "ticketType", label: "Ticket type", type: "pick", options: Api.meta.ticketTypes || [], value: crash.ticketType || undefined },
                     { key: "priority", label: "Priority", type: "pick", options: Api.meta.priorities || [], value: crash.priority || undefined },
                     { key: "warrantyBasis", label: "Warranty", type: "pick", options: Theme.options(Api.meta.warrantyBases), value: crash.warrantyBasis || undefined },
                     { key: "repairCategory", label: "Repair category", type: "pick", options: Api.meta.repairCategories || [], value: crash.repairCategory || undefined },
                     { key: "causeCategory", label: "Cause", type: "pick", options: Api.meta.causeCategories || [], value: crash.causeCategory || undefined }],
            onOk: function(v) { v.rowVersion = crash.rowVersion; act("PUT", "/api/crashes/" + crashId, v, function() { changed("Saved.") }) } })
    }
    function addPart() {
        Api.call("GET", "/api/inventory/balances", null, function(ok, data, error) {
            if (!ok) { Theme.error(error); return }
            var options = []
            for (var i = 0; i < data.balances.length; ++i) {
                var b = data.balances[i]
                if (b.availableQty > 0 && b.warehouseOwner === "DEALER")
                    options.push({ value: i, label: b.materialCode + "  " + b.description, note: Theme.qty(b.availableQty) + " available  ·  " + Theme.label(b.ownership) + "  ·  " + b.warehouseName })
            }
            if (options.length === 0) { Theme.error("There is no free stock in your store. Ask Chennai for the parts first."); return }
            form.show({ title: "Part for this repair", okText: "Add",
                fields: [{ key: "stock", label: "Part from your stock", type: "pick", options: options, required: true },
                         { key: "qty", label: "Quantity", type: "number", value: 1, required: true },
                         { key: "used", label: "Already fitted (otherwise it is only reserved)", type: "check", value: true }],
                onOk: function(v) {
                    var b = data.balances[v.stock]
                    act("POST", "/api/crashes/" + crashId + "/parts", { componentId: b.componentId, qty: v.qty, warehouseId: b.warehouseId, ownership: b.ownership, action: v.used ? "CONSUME" : "RESERVE", clientRef: Api.newUuid() },
                        function() { changed("Part added.") })
                } })
        })
    }

    // ---- summary ---------------------------------------------------------------
    Card {
        RowLayout {
            Layout.fillWidth: true
            Text { text: page.crash.crashNo || ""; color: Theme.navy; font.pixelSize: 19; font.bold: true; Layout.fillWidth: true }
            Badge { text: Theme.label(page.status); tone: Theme.statusColor(page.status) }
        }
        KeyValue { label: "Drone"; value: (page.crash.serialNo || "") + (page.crash.uin ? "  ·  " + page.crash.uin : "") + (page.crash.modelCode ? "  ·  " + page.crash.modelCode : "") }
        KeyValue { label: "Customer"; value: (page.crash.customerName || "") + (page.crash.customerMobile ? "  ·  " + page.crash.customerMobile : "") }
        KeyValue { label: "Crash time"; value: Theme.fmtDateTime(page.crash.crashAt) }
        KeyValue { label: "Place"; value: [page.crash.locality, page.crash.district, page.crash.state].filter(function(x) { return !!x }).join(", ") }
        KeyValue { label: "What happened"; value: page.crash.description || "" }
        KeyValue { label: "Pilot"; value: (page.crash.pilotName || "") + (page.crash.pilotMobile ? "  ·  " + page.crash.pilotMobile : "") }
        KeyValue { label: "Warranty"; value: page.crash.warrantyBasis ? Theme.label(page.crash.warrantyBasis) : (page.crash.warrantyExpiry ? "until " + Theme.fmtDate(page.crash.warrantyExpiry) : "") }
        KeyValue { label: "Dealer"; value: (page.crash.dealerName || "") + (page.crash.dealerMobile ? "  ·  " + page.crash.dealerMobile : "") }
        KeyValue { label: "Classification"; value: [page.crash.ticketType, page.crash.priority, page.crash.repairCategory, page.crash.causeCategory].filter(function(x) { return !!x }).join("  ·  ") }
        KeyValue { label: "QC"; value: [page.crash.qcCategory, page.crash.qcRemarks].filter(function(x) { return !!x }).join("  ·  ") }
        KeyValue { label: "Old ticket no."; value: page.crash.legacyTicketNo || "" }
    }

    // ---- next steps --------------------------------------------------------------
    Card {
        id: actionCard
        title: "Next step"
        visible: !page.fromCache && actionFlow.implicitHeight > 0
        Flow {
            id: actionFlow
            Layout.fillWidth: true
            spacing: 8
            Repeater {
                model: page.possibleSteps
                delegate: Btn { required property var modelData; text: modelData.label; highlighted: !modelData.danger; onClicked: page.step(modelData) }
            }
            Btn { visible: Api.can("crash.assign") && ["ACKNOWLEDGED", "DEALER_ASSIGNED", "BLOCKED"].indexOf(page.status) >= 0; text: page.crash.assignedDealerId ? "Assign another dealer" : "Assign a dealer"; highlighted: !page.crash.assignedDealerId; onClicked: page.assign() }
            Btn { visible: Api.can("crash.inspect") && (page.status === "DEALER_ASSIGNED" || page.status === "FIELD_INSPECTION"); text: page.status === "FIELD_INSPECTION" ? "Continue the inspection" : "Start the inspection"; highlighted: true
                     onClicked: Theme.open("InspectionPage", { crashId: page.crashId, crashNo: page.crash.crashNo }) }
            Btn { visible: Api.can("crash.approve_repair") && page.status === "ASSESSMENT_SUBMITTED"; text: "Approve the repair"; highlighted: true; onClicked: page.decide(true) }
            Btn { visible: Api.can("crash.approve_repair") && page.status === "ASSESSMENT_SUBMITTED"; text: "Reject the repair"; onClicked: page.decide(false) }
            Btn { visible: Api.can("inventory.request") && Api.party === "DEALER" && ["REPAIR_APPROVED", "PARTS_REQUESTED"].indexOf(page.status) >= 0; text: "Ask Chennai for parts"
                     onClicked: Theme.open("PartsRequestsPage", { newForCrashId: page.crashId, newForCrashNo: page.crash.crashNo }) }
            Btn { visible: Api.can("invoice.prepare") && !page.crash.invoice && ["REPAIR_APPROVED", "PARTS_REQUESTED", "PARTS_AVAILABLE", "REPAIR_IN_PROGRESS", "REPAIR_COMPLETED", "CUSTOMER_HANDOVER", "QC_PENDING", "CLOSED"].indexOf(page.status) >= 0
                     text: "Start the invoice"
                     onClicked: page.act("POST", "/api/invoices", { crashId: page.crashId }, function(d) { Theme.open("InvoicePage", { invoiceId: d.invoice.invoiceId }) }) }
            Btn { visible: Api.can("crash.assign") && page.status === "REPORTED"; text: "Duplicate report"; onClicked: page.duplicate() }
            Btn { visible: Api.can("crash.assign") && ["CLOSED", "DUPLICATE", "REJECTED"].indexOf(page.status) < 0; text: "Classification"; flat: true; onClicked: page.classify() }
        }
    }
    Card {
        visible: (page.crash.possibleDuplicates || []).length > 0 && page.status === "REPORTED"
        title: "Possibly the same crash"
        Repeater {
            model: page.crash.possibleDuplicates || []
            delegate: Text { required property var modelData; text: modelData.crashNo + "  ·  " + Theme.fmtDateTime(modelData.crashAt) + "  ·  " + Theme.label(modelData.status); color: Theme.accent; font.pixelSize: 14
                             TapHandler { onTapped: Theme.open("CrashPage", { crashId: modelData.crashId }) } }
        }
    }

    // ---- invoice -----------------------------------------------------------------
    Card {
        visible: !!page.crash.invoice
        title: "Invoice"
        RowLayout {
            Layout.fillWidth: true
            Text { text: page.crash.invoice ? page.crash.invoice.invoiceNo : ""; color: Theme.text; font.pixelSize: 15; Layout.fillWidth: true }
            Badge { text: page.crash.invoice ? Theme.label(page.crash.invoice.status) : ""; tone: Theme.statusColor(page.crash.invoice ? page.crash.invoice.status : "") }
            Btn { visible: page.canSeeInvoices; text: "Open"; flat: true; onClicked: Theme.open("InvoicePage", { invoiceId: page.crash.invoice.invoiceId }) }
        }
        KeyValue { label: "Billed to"; value: page.crash.invoice ? Theme.label(page.crash.invoice.billTo) : "" }
    }

    // ---- inspection ---------------------------------------------------------------
    Repeater {
        model: page.crash.inspections || []
        delegate: Card {
            required property var modelData
            title: "Inspection" + (modelData.submittedAt ? " sent " + Theme.fmtDateTime(modelData.submittedAt) : " (draft)")
            KeyValue { label: "Findings"; value: modelData.findings || "" }
            KeyValue { label: "Condition"; value: modelData.droneCondition || "" }
            KeyValue { label: "Remarks"; value: modelData.remarks || "" }
            Repeater {
                model: modelData.items || []
                delegate: RowLayout {
                    required property var modelData
                    Layout.fillWidth: true
                    Text { text: modelData.materialCode + "  " + modelData.description; color: Theme.text; font.pixelSize: 14; Layout.fillWidth: true; wrapMode: Text.Wrap }
                    Badge { text: Theme.label(modelData.action); tone: Theme.primary }
                    Text { text: "× " + Theme.qty(modelData.qty); color: Theme.text; font.pixelSize: 14; font.bold: true }
                }
            }
        }
    }

    // ---- parts used on this repair ---------------------------------------------------
    Card {
        visible: Api.can("inventory.consume") && (page.parts.length > 0 || page.partsEditable || ["REPAIR_APPROVED", "PARTS_REQUESTED", "PARTS_AVAILABLE", "REPAIR_IN_PROGRESS"].indexOf(page.status) >= 0)
        title: "Parts on this repair"
        Text { visible: page.parts.length === 0; text: "No parts recorded yet"; color: Theme.muted; font.pixelSize: 13 }
        Repeater {
            model: page.parts
            delegate: ColumnLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: 2
                RowLayout {
                    Layout.fillWidth: true
                    Text { text: modelData.materialCode + "  " + modelData.description; color: Theme.text; font.pixelSize: 14; Layout.fillWidth: true; wrapMode: Text.Wrap }
                    Text { text: "× " + Theme.qty(modelData.qty); color: Theme.text; font.pixelSize: 14; font.bold: true }
                    Badge { text: Theme.label(modelData.stockStatus); tone: Theme.statusColor(modelData.stockStatus) }
                }
                RowLayout {
                    Layout.fillWidth: true
                    Text {
                        text: modelData.dealerPrice !== undefined ? "Dealer price " + Theme.money(modelData.dealerPrice) + "  ·  margin " + Theme.money(modelData.dealerMarginAmt) : "Customer price " + Theme.money(modelData.customerPrice)
                        color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true
                    }
                    Btn { visible: page.partsEditable && modelData.stockStatus === "RESERVED"; text: "Mark as fitted"; flat: true
                             onClicked: page.act("POST", "/api/crashes/" + page.crashId + "/parts/" + modelData.lineId + "/consume", {}, function() { page.changed() }) }
                    Btn { visible: page.partsEditable; text: "Remove"; flat: true
                             onClicked: page.form.show({ title: "Remove this part?", text: "The part goes back into your stock.", okText: "Remove", danger: true,
                                 onOk: function() { page.act("DELETE", "/api/crashes/" + page.crashId + "/parts/" + modelData.lineId + "?returnStock=1", null, function() { page.changed() }) } }) }
                }
            }
        }
        Btn { visible: !page.fromCache && ["REPAIR_APPROVED", "PARTS_REQUESTED", "PARTS_AVAILABLE", "REPAIR_IN_PROGRESS"].indexOf(page.status) >= 0 && (page.partsEditable || page.parts.length === 0)
                 text: "Add a part"; onClicked: page.addPart() }
    }

    // ---- history --------------------------------------------------------------------
    Card {
        title: "History"
        Repeater {
            model: (page.crash.history || []).slice().reverse()
            delegate: RowLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: 10
                Rectangle { width: 10; height: 10; radius: 5; color: Theme.statusColor(modelData.toStatus); Layout.alignment: Qt.AlignTop; Layout.topMargin: 5 }
                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: 0
                    Text { text: Theme.label(modelData.toStatus); color: Theme.text; font.pixelSize: 14; font.bold: true }
                    Text { text: Theme.fmtDateTime(modelData.changedAt) + "  ·  " + (modelData.changedByName || ""); color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.Wrap }
                    Text { visible: !!modelData.remarks; text: modelData.remarks || ""; color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true; wrapMode: Text.Wrap }
                }
            }
        }
    }
}
