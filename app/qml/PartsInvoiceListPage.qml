import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Parts invoices: Dhaksha's tax invoices to dealers for parts bought on a parts request.
// Chennai sees all of them, a dealer its own. Raised from the parts request by the super admin.
ListPage {
    id: page
    title: "Parts invoices"
    searchHint: "Search invoice number, dealer, parts request"
    emptyText: "No parts invoices yet"
    chips: [{ key: "OPEN", label: "Not paid" }, { key: "ALL", label: "All" }]
    function stateText(s) { return { UNPAID: "Not paid", PARTLY_PAID: "Partly paid", PAID: "Paid", CANCELLED: "Cancelled" }[s] || s }
    function stateTone(s) { return s === "PAID" ? Theme.good : s === "CANCELLED" ? Theme.muted : s === "PARTLY_PAID" ? "#7A4CD0" : Theme.accent }
    filter: function(row, text, chip) {
        if (chip === "OPEN" && (row.paymentStatus === "PAID" || row.paymentStatus === "CANCELLED")) return false
        return Theme.matches(text, [row.invoiceNo, row.dealerName || "", row.requestNo || "", stateText(row.paymentStatus)])
    }
    function load() {
        loading = true
        Api.get("/api/parts-invoices", function(ok, data, error, cached) {
            loading = false; failure = ok ? "" : error; fromCache = cached
            if (ok) rows = data.partsInvoices
        })
    }
    // Dhaksha's own details, printed on every invoice. Needed before the first invoice can be raised.
    function companyDetails() {
        Api.call("GET", "/api/company", null, function(ok, data, error) {
            if (!ok) { Theme.error(error); return }
            var c = data.company || {}
            form.show({ title: "Company details", okText: "Save",
                text: "These are printed on every parts invoice as the seller. An invoice already raised keeps the details of its day.",
                fields: [{ key: "legalName", label: "Name of the company", required: true, value: c.legalName },
                         { key: "address", label: "Address", type: "area", required: true, value: c.address },
                         { key: "gstin", label: "GSTIN (15 characters)", required: true, value: c.gstin },
                         { key: "pan", label: "PAN", value: c.pan }, { key: "phone", label: "Phone", value: c.phone }, { key: "email", label: "E-mail", value: c.email },
                         { key: "bankName", label: "Bank", value: c.bankName }, { key: "bankAccount", label: "Account number", value: c.bankAccount },
                         { key: "bankIfsc", label: "IFSC", value: c.bankIfsc },
                         { key: "invoiceNote", label: "Terms printed under the invoice", type: "area", value: c.invoiceNote }],
                onOk: function(v) { act("PUT", "/api/company", v, function() { Theme.notify("Company details saved.") }) } })
        })
    }
    actions: Btn { visible: Api.can("parts_invoice.raise"); text: "Company details"; flat: true; onClicked: page.companyDetails() }
    delegate: Card {
        required property var modelData
        width: ListView.view.width
        spacing: 3
        RowLayout {
            Layout.fillWidth: true
            Text { text: modelData.invoiceNo; color: Theme.navy; font.pixelSize: 15; font.bold: true; Layout.fillWidth: true }
            Badge { text: page.stateText(modelData.paymentStatus); tone: page.stateTone(modelData.paymentStatus) }
            Text { text: Theme.money(modelData.total); color: Theme.text; font.pixelSize: 15; font.bold: true }
        }
        Text {
            text: [modelData.dealerName, modelData.requestNo, Theme.fmtDate(modelData.invoiceDate)].filter(function(x) { return !!x }).join("  ·  ")
            color: Theme.text; font.pixelSize: 13; Layout.fillWidth: true; wrapMode: Text.Wrap
        }
        Text {
            visible: modelData.paymentStatus === "PARTLY_PAID" || modelData.paymentStatus === "UNPAID"
            text: "Still to pay " + Theme.money(modelData.balance) + (modelData.paid > 0 ? "  ·  paid " + Theme.money(modelData.paid) : "")
            color: Theme.muted; font.pixelSize: 12
        }
        TapHandler { onTapped: Theme.open("PartsInvoicePage", { partsInvoiceId: modelData.partsInvoiceId }) }
    }
}
