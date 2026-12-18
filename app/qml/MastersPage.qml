import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

// Dealers, customers, drones, components and stores. Everyone at Chennai can look;
// adding and changing needs the master-data permission.
ListPage {
    id: page
    title: "Masters"
    emptyText: "Nothing here yet"
    chips: [{ key: "dealers", label: "Dealers" }, { key: "customers", label: "Customers" }, { key: "drones", label: "Drones" },
            { key: "components", label: "Components" }, { key: "warehouses", label: "Stores" }, { key: "priceLists", label: "Price lists" }]
    property var all: ({})
    rows: all[chip] || []
    onChipChanged: load()
    readonly property var kinds: ({
        dealers: { path: "/api/dealers", title: function(r) { return r.legalName }, sub: function(r) { return [r.dealerCode, r.contactPerson, r.mobile, "SAP " + (r.sapCodes || []).filter(function(s) { return s.isActive }).map(function(s) { return s.sapVendorCode }).join(", "), Theme.label(r.status)].filter(function(x) { return !!x && x !== "SAP " }).join("  ·  ") } },
        customers: { path: "/api/customers", title: function(r) { return r.name }, sub: function(r) { return [r.customerCode, Theme.label(r.customerType), r.droneCount + " drones", r.mobile, r.district].filter(function(x) { return !!x }).join("  ·  ") } },
        drones: { path: "/api/drones", title: function(r) { return r.serialNo + (r.uin ? "  ·  " + r.uin : "") }, sub: function(r) { return [r.modelName || r.modelCode, r.customerName, r.warrantyStatus, r.warrantyExpiry ? "until " + Theme.fmtDate(r.warrantyExpiry) : ""].filter(function(x) { return !!x }).join("  ·  ") } },
        components: { path: "/api/components", title: function(r) { return r.materialCode + "  " + r.description }, sub: function(r) { return [r.uom, r.hsnCode ? "HSN " + r.hsnCode : "", r.reorderLevel > 0 ? "reorder at " + Theme.qty(r.reorderLevel) : ""].filter(function(x) { return !!x }).join("  ·  ") } },
        warehouses: { path: "/api/warehouses", title: function(r) { return r.name }, sub: function(r) { return [r.warehouseCode, r.owner === "CHENNAI" ? "Dhaksha Chennai" : r.dealerName, r.sapPlant ? "SAP plant " + r.sapPlant : ""].filter(function(x) { return !!x }).join("  ·  ") } },
        priceLists: { path: "/api/price-lists", title: function(r) { return r.name }, sub: function(r) { return [Theme.label(r.status), r.effectiveFrom ? "from " + Theme.fmtDate(r.effectiveFrom) : "", r.effectiveTo ? "to " + Theme.fmtDate(r.effectiveTo) : ""].filter(function(x) { return !!x }).join("  ·  ") } }
    })
    filter: function(row, text) { var k = kinds[chip]; return Theme.matches(text, [k.title(row), k.sub(row)]) }
    function load() {
        var key = chip
        if (key === "priceLists" && !Api.can("price.view_dealer")) { failure = "You do not have access to price lists."; return }
        loading = true
        Api.get(kinds[key].path, function(ok, data, error, cached) {
            loading = false; failure = ok ? "" : error; fromCache = cached
            if (!ok) return
            var copy = {}
            for (var k in all) copy[k] = all[k]
            copy[key] = data[key]
            all = copy
        })
    }
    function done(text) { return function() { Theme.notify(text); load() } }
    function add() {
        if (chip === "dealers")
            form.show({ title: "New dealer", okText: "Add", fields: [{ key: "legalName", label: "Name of the firm", required: true }, { key: "contactPerson", label: "Contact person" }, { key: "mobile", label: "Mobile" },
                    { key: "email", label: "E-mail" }, { key: "gstin", label: "GSTIN" }, { key: "address", label: "Address", type: "area" }, { key: "sapVendorCode", label: "SAP vendor code (more can be added later)" }],
                onOk: function(v) {
                    var sap = v.sapVendorCode; delete v.sapVendorCode
                    act("POST", "/api/dealers", v, function(d) {
                        if (sap) act("POST", "/api/dealers/" + d.dealer.dealerId + "/sap-codes", { sapVendorCode: sap }, done("Dealer " + d.dealer.dealerCode + " added."))
                        else done("Dealer " + d.dealer.dealerCode + " added.")()
                    })
                } })
        else if (chip === "customers")
            form.show({ title: "New customer", okText: "Add", fields: [{ key: "name", label: "Name", required: true }, { key: "customerType", label: "Kind", type: "pick", options: Theme.options(Api.meta.customerTypes), value: "OTHER", required: true },
                    { key: "contactPerson", label: "Contact person" }, { key: "mobile", label: "Mobile" }, { key: "district", label: "District" }, { key: "state", label: "State" }],
                onOk: function(v) { act("POST", "/api/customers", v, function(d) { done("Customer " + d.customer.customerCode + " added.")() }) } })
        else if (chip === "components")
            form.show({ title: "New component", okText: "Add", fields: [{ key: "materialCode", label: "Material code", required: true }, { key: "description", label: "Description", required: true }, { key: "hsnCode", label: "HSN code" },
                    { key: "uom", label: "Unit", value: "EA" }, { key: "reorderLevel", label: "Reorder level", type: "number" }],
                onOk: function(v) { act("POST", "/api/components", v, done("Component added.")) } })
        else if (chip === "drones" || chip === "warehouses") {
            Api.call("GET", chip === "drones" ? "/api/customers" : "/api/dealers", null, function(ok, data, error) {
                if (!ok) { Theme.error(error); return }
                if (chip === "warehouses") {
                    form.show({ title: "New store", okText: "Add", fields: [{ key: "name", label: "Name", required: true }, { key: "warehouseCode", label: "Short code", required: true },
                            { key: "dealerId", label: "Dealer (leave empty for a Dhaksha store)", type: "pick", options: data.dealers.map(function(d) { return { value: d.dealerId, label: d.legalName, note: d.dealerCode } }) },
                            { key: "sapPlant", label: "SAP plant" }, { key: "sapStorageLoc", label: "SAP storage location" }],
                        onOk: function(v) { v.owner = v.dealerId ? "DEALER" : "CHENNAI"; act("POST", "/api/warehouses", v, done("Store added.")) } })
                    return
                }
                Api.call("GET", "/api/models", null, function(ok2, m, error2) {
                    if (!ok2) { Theme.error(error2); return }
                    form.show({ title: "New drone", okText: "Add", fields: [{ key: "serialNo", label: "Serial number", required: true }, { key: "uin", label: "UIN" },
                            { key: "modelCode", label: "Model", type: "pick", options: m.models.map(function(x) { return { value: x.modelCode, label: x.modelName, note: x.modelCode } }), required: true },
                            { key: "customerId", label: "Customer", type: "pick", options: data.customers.map(function(c) { return { value: c.customerId, label: c.name, note: c.customerCode } }), required: true },
                            { key: "saleInvoiceDate", label: "Sale invoice date (warranty runs 366 days from it)", type: "date" }, { key: "amcExpiry", label: "AMC valid until", type: "date" }],
                        onOk: function(v) { act("POST", "/api/drones", v, done("Drone added.")) } })
                })
            })
        }
    }
    function tapped(r) {
        if (chip === "priceLists" && r.status === "DRAFT" && Api.can("price.manage"))
            form.show({ title: "Approve “" + r.name + "”?", text: "The prices of this list apply to parts recorded from its start date.", okText: "Approve", fields: [{ key: "remarks", label: "Remarks" }],
                onOk: function(v) { act("POST", "/api/price-lists/" + r.priceListId + "/approve", v, done("Price list approved.")) } })
        else if (chip === "dealers" && Api.can("master.manage"))
            form.show({ title: r.legalName, okText: "Add the code", text: "Add another SAP vendor code for this dealer. The dealer picks one code per invoice.",
                fields: [{ key: "sapVendorCode", label: "SAP vendor code", required: true }, { key: "label", label: "Label (what the code is used for)" }],
                onOk: function(v) { act("POST", "/api/dealers/" + r.dealerId + "/sap-codes", v, done("SAP code added.")) } })
    }
    actions: Btn { visible: Api.can("master.manage") && page.chip !== "priceLists"; text: "Add"; highlighted: true; onClicked: page.add() }
    delegate: Card {
        required property var modelData
        width: ListView.view.width
        spacing: 3
        Text { text: page.kinds[page.chip] ? page.kinds[page.chip].title(modelData) || "" : ""; color: Theme.navy; font.pixelSize: 15; font.bold: true; Layout.fillWidth: true; wrapMode: Text.Wrap }
        Text { text: page.kinds[page.chip] ? page.kinds[page.chip].sub(modelData) || "" : ""; color: Theme.muted; font.pixelSize: 12; Layout.fillWidth: true; wrapMode: Text.Wrap }
        TapHandler { onTapped: page.tapped(modelData) }
    }
}
