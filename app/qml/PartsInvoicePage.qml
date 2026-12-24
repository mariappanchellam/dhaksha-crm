import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// One parts invoice: seller, dealer, lines with HSN and GST, totals, payments.
// The super admin records payments and can cancel it while nothing is paid; everyone who sees it can print it.
PageBase {
    id: page
    title: inv.invoiceNo || "Parts invoice"
    property int partsInvoiceId: 0
    property var inv: ({})
    readonly property bool mine: Api.can("parts_invoice.raise")
    function stateText(s) { return { UNPAID: "Not paid", PARTLY_PAID: "Partly paid", PAID: "Paid", CANCELLED: "Cancelled" }[s] || "" }
    function load() {
        loading = true
        Api.get("/api/parts-invoices/" + partsInvoiceId, function(ok, data, error, cached) {
            loading = false; failure = ok ? "" : error; fromCache = cached
            if (ok) inv = data.partsInvoice
        })
    }
    function took(data) { inv = data.partsInvoice; Theme.changed("partsInvoice") }
    // The tax invoice as a page to print or save as PDF.
    function printIt() {
        loading = true
        Api.call("GET", "/api/parts-invoices/" + partsInvoiceId + "/document", null, function(ok, data, error) {
            loading = false
            if (!ok) { Theme.error(error); return }
            Theme.notify(Api.openDocument(data.fileName, data.html))
        })
    }
    function recordPayment() {
        form.show({ title: "Payment received on " + inv.invoiceNo, okText: "Record",
            text: "Still to pay: " + Theme.money(inv.balance) + ". A payment is never edited afterwards; a wrong one is reversed.",
            fields: [{ key: "amount", label: "Amount received", type: "number", required: true, value: inv.balance },
                     { key: "paidOn", label: "Date received", type: "date", required: true, value: Api.today() },
                     { key: "reference", label: "UTR or cheque number" }, { key: "mode", label: "How (NEFT, cheque, cash ...)" }, { key: "remarks", label: "Remarks" }],
            onOk: function(v) { v.kind = "PAYMENT"; act("POST", "/api/parts-invoices/" + partsInvoiceId + "/payments", v, took, "Payment recorded.") } })
    }
    function reversePayment() {
        form.show({ title: "Reverse a payment on " + inv.invoiceNo, okText: "Reverse",
            text: "Paid so far: " + Theme.money(inv.paid) + ". The reversal is recorded beside the payment.",
            fields: [{ key: "amount", label: "Amount to reverse", type: "number", required: true },
                     { key: "remarks", label: "Why", required: true }],
            onOk: function(v) { v.kind = "REVERSAL"; act("POST", "/api/parts-invoices/" + partsInvoiceId + "/payments", v, took, "Reversal recorded.") } })
    }
    function cancelIt() {
        form.show({ title: "Cancel " + inv.invoiceNo + "?", okText: "Cancel the invoice",
            text: "The invoice stays on record as cancelled and its number is not used again. The parts can then be invoiced again.",
            fields: [{ key: "reason", label: "Why", required: true }],
            onOk: function(v) { act("POST", "/api/parts-invoices/" + partsInvoiceId + "/cancel", v, took, "Invoice cancelled.") } })
    }

    Card {
        RowLayout {
            Layout.fillWidth: true
            Text { text: page.inv.invoiceNo || ""; color: Theme.navy; font.pixelSize: 18; font.bold: true; Layout.fillWidth: true }
            Badge { visible: !!page.inv.paymentStatus; text: page.stateText(page.inv.paymentStatus)
                    tone: page.inv.paymentStatus === "PAID" ? Theme.good : page.inv.paymentStatus === "CANCELLED" ? Theme.muted : Theme.accent }
        }
        Text { visible: page.inv.status === "CANCELLED"; text: "Cancelled: " + (page.inv.cancelReason || ""); color: Theme.bad; font.pixelSize: 13; Layout.fillWidth: true; wrapMode: Text.Wrap }
        KeyValue { label: "Tax invoice date"; value: Theme.fmtDate(page.inv.invoiceDate) }
        KeyValue { label: "Parts request"; value: page.inv.requestNo || "" }
        KeyValue { label: "Billed to"; value: (page.inv.buyer || {}).legalName ? page.inv.buyer.legalName + "  (" + (page.inv.dealerCode || "") + ")" : "" }
        KeyValue { label: "Dealer's GSTIN"; value: (page.inv.buyer || {}).gstin || "" }
        KeyValue { label: "Dealer's address"; value: (page.inv.buyer || {}).address || "" }
        KeyValue { label: "Seller"; value: (page.inv.seller || {}).legalName ? page.inv.seller.legalName + "  ·  GSTIN " + page.inv.seller.gstin : "" }
        KeyValue { label: "Place of supply"; value: page.inv.placeOfSupply ? page.inv.placeOfSupplyName + " (" + page.inv.placeOfSupply + ")" : "" }
    }
    Card {
        title: "Goods"
        Repeater {
            model: page.inv.lines || []
            delegate: ColumnLayout {
                required property var modelData
                Layout.fillWidth: true
                spacing: 1
                RowLayout {
                    Layout.fillWidth: true
                    Text { text: modelData.materialCode + "  " + modelData.description; color: Theme.text; font.pixelSize: 14; font.bold: true; Layout.fillWidth: true; wrapMode: Text.Wrap }
                    Text { text: Theme.money(modelData.lineTotal); color: Theme.text; font.pixelSize: 14; font.bold: true }
                }
                Text {
                    text: Theme.qty(modelData.qty) + " " + modelData.uom + " × " + Theme.money(modelData.unitPrice) + " = " + Theme.money(modelData.taxable)
                          + "  ·  GST " + Theme.percent(modelData.gstRate) + " " + Theme.money(modelData.tax) + "  ·  HSN " + modelData.hsnCode
                    color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.Wrap
                }
            }
        }
    }
    Card {
        title: "Amounts"
        KeyValue { label: "Taxable value"; value: page.inv.taxableTotal !== undefined ? Theme.money(page.inv.taxableTotal) : "" }
        KeyValue { label: "CGST"; value: page.inv.interState === false ? Theme.money(page.inv.cgst) : "" }
        KeyValue { label: "SGST"; value: page.inv.interState === false ? Theme.money(page.inv.sgst) : "" }
        KeyValue { label: "IGST"; value: page.inv.interState === true ? Theme.money(page.inv.igst) : "" }
        KeyValue { label: "Total"; strong: true; value: page.inv.total !== undefined ? Theme.money(page.inv.total) : "" }
        KeyValue { label: "In words"; value: page.inv.amountInWords || "" }
        KeyValue { label: "Paid"; value: page.inv.paid !== undefined ? Theme.money(page.inv.paid) : "" }
        KeyValue { label: "Still to pay"; strong: true; value: page.inv.balance !== undefined && page.inv.status === "ISSUED" ? Theme.money(page.inv.balance) : "" }
    }
    Card {
        title: "Payments"
        visible: (page.inv.payments || []).length > 0
        Repeater {
            model: page.inv.payments || []
            delegate: RowLayout {
                required property var modelData
                Layout.fillWidth: true
                Text {
                    text: Theme.fmtDate(modelData.paidOn) + (modelData.reference ? "  ·  " + modelData.reference : "") + (modelData.mode ? "  ·  " + modelData.mode : "")
                          + (modelData.kind === "REVERSAL" ? "  ·  reversal" : "") + (modelData.remarks ? "  ·  " + modelData.remarks : "")
                    color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true; wrapMode: Text.Wrap
                }
                Text { text: (modelData.kind === "REVERSAL" ? "− " : "") + Theme.money(modelData.amount); color: modelData.kind === "REVERSAL" ? Theme.bad : Theme.text; font.pixelSize: 14; font.bold: true }
            }
        }
    }
    Card {
        title: "Next step"
        visible: !page.fromCache && !!page.inv.invoiceNo
        Flow {
            Layout.fillWidth: true
            spacing: 8
            Btn { objectName: "printInvoice"; text: "Print or save the tax invoice"; highlighted: true; onClicked: page.printIt() }
            Btn { visible: page.mine && page.inv.status === "ISSUED" && page.inv.balance > 0; text: "Record a payment"; onClicked: page.recordPayment() }
            Btn { visible: page.mine && page.inv.status === "ISSUED" && page.inv.paid > 0; text: "Reverse a payment"; flat: true; onClicked: page.reversePayment() }
            Btn { visible: page.mine && page.inv.status === "ISSUED" && !(page.inv.paid > 0); text: "Cancel the invoice"; flat: true; onClicked: page.cancelIt() }
        }
    }
}
