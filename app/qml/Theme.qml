pragma Singleton
import QtQuick

// Colours, formatting helpers, and the app-wide signals (toast, open a page).
QtObject {
    readonly property color navy: "#17362B"
    readonly property color primary: "#1F6B4F"
    readonly property color accent: "#C8702A"
    readonly property color bg: "#F4F1EA"
    readonly property color card: "#FFFFFF"
    readonly property color text: "#1D2320"
    readonly property color muted: "#68716C"
    readonly property color line: "#DDD8CC"
    readonly property color good: "#1E9E61"
    readonly property color warn: "#C98A00"
    readonly property color bad: "#B4441C"
    readonly property color soft: "#E7F0EB"

    signal toast(string message, bool isError)
    function notify(message) { toast(message, false) }
    function error(message) { toast(message, true) }

    // Any page asks the home screen to show another page: Theme.open("CrashPage", {crashId: 12})
    signal open(string page, var properties)
    // A page tells the lists behind it that something changed.
    signal changed(string what)

    readonly property var labels: ({
        REPORTED: "Reported", ACKNOWLEDGED: "Acknowledged", DEALER_ASSIGNED: "Dealer assigned", FIELD_INSPECTION: "Field inspection",
        ASSESSMENT_SUBMITTED: "Assessment submitted", REPAIR_APPROVED: "Repair approved", PARTS_REQUESTED: "Parts requested",
        PARTS_AVAILABLE: "Parts available", REPAIR_IN_PROGRESS: "Repair in progress", REPAIR_COMPLETED: "Repair completed",
        CUSTOMER_HANDOVER: "Handed over", QC_PENDING: "QC pending", CLOSED: "Closed", REJECTED: "Rejected", BLOCKED: "Blocked",
        DUPLICATE: "Duplicate", DRAFT: "Draft", SUBMITTED: "Submitted", VERIFICATION_PENDING: "Under verification",
        CLARIFICATION_REQUIRED: "Clarification needed", APPROVED: "Approved", PAYMENT_PROCESSING: "Payment in process",
        PARTIALLY_PAID: "Partly paid", FULLY_PAID: "Fully paid", PARTIALLY_DISPATCHED: "Partly dispatched", DISPATCHED: "Dispatched",
        RECEIVED: "Received", CANCELLED: "Cancelled", IN_TRANSIT: "In transit", PARTIALLY_RECEIVED: "Partly received",
        SUPERSEDED: "Replaced", PENDING_APPROVAL: "Waiting for approval", ACTIVE: "Active", INACTIVE: "Inactive",
        COMPONENT: "Parts (dealer price)", DEALER_MARGIN: "Dealer margin", SERVICE: "Service charges", TRAVEL: "Travel", FOOD: "Food",
        ACCOMMODATION: "Accommodation", OTHER_EXPENSE: "Other expenses", TAX: "GST", IN_WARRANTY: "In warranty",
        OUT_OF_WARRANTY: "Out of warranty", AMC: "AMC", INSURANCE: "Insurance", DEALER_OWNED: "Dealer owned", CONSIGNMENT: "Consignment",
        RESERVED: "Reserved", CONSUMED: "Used", GREEN: "Green", GREEN_MONITOR: "Green (watch)", YELLOW: "Yellow",
        YELLOW_URGENT: "Yellow (urgent)", RED: "Red", DHAKSHA: "Dhaksha", CUSTOMER: "Customer", DEALER: "Dealer", CHENNAI: "Dhaksha Chennai",
        INITIAL: "First", REVISED: "Revised", SUPPLEMENTARY: "Supplementary", PAYMENT: "Payment", REVERSAL: "Reversal", ADJUSTMENT: "Adjustment"
    })
    function label(code) {
        if (code === undefined || code === null || code === "") return ""
        if (labels[code] !== undefined) return labels[code]
        var s = String(code).replace(/_/g, " ").toLowerCase()
        return s.charAt(0).toUpperCase() + s.substring(1)
    }
    function statusColor(s) {
        switch (s) {
        case "REPORTED": case "SUBMITTED": case "PENDING_APPROVAL": return "#C98A00"
        case "ACKNOWLEDGED": case "DEALER_ASSIGNED": case "FIELD_INSPECTION": case "VERIFICATION_PENDING": case "IN_TRANSIT": return "#1463C8"
        case "ASSESSMENT_SUBMITTED": case "CLARIFICATION_REQUIRED": case "PARTS_REQUESTED": return "#C8702A"
        case "REPAIR_APPROVED": case "PARTS_AVAILABLE": case "REPAIR_IN_PROGRESS": case "APPROVED": case "PAYMENT_PROCESSING":
        case "PARTIALLY_PAID": case "PARTIALLY_DISPATCHED": case "DISPATCHED": case "RESERVED": return "#7A4CD0"
        case "REPAIR_COMPLETED": case "CUSTOMER_HANDOVER": case "QC_PENDING": return "#0E8C8C"
        case "CLOSED": case "FULLY_PAID": case "RECEIVED": case "ACTIVE": case "CONSUMED": return "#1E9E61"
        case "REJECTED": case "BLOCKED": return "#C63C3C"
        }
        return "#66758C"
    }
    function bandColor(band) {
        switch (band) {
        case "GREEN": case "GREEN_MONITOR": return "#1E9E61"
        case "YELLOW": case "YELLOW_URGENT": return "#C98A00"
        case "RED": return "#C63C3C"
        }
        return "#66758C"
    }
    function money(v) {
        var n = Number(v) || 0
        return "₹ " + n.toLocaleString(Qt.locale("en_IN"), "f", 2)
    }
    function qty(v) {
        var n = Number(v) || 0
        return Math.round(n) === n ? String(n) : n.toFixed(2)
    }
    function percent(v) { return (Math.round((Number(v) || 0) * 1000) / 10) + " %" }
    // "2026-12-01" -> "01 Dec 2026"
    function fmtDate(iso) {
        if (!iso) return ""
        var p = String(iso).substring(0, 10).split("-")
        if (p.length !== 3) return iso
        var months = ["Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"]
        return p[2] + " " + months[parseInt(p[1], 10) - 1] + " " + p[0]
    }
    function fmtDateTime(iso) {
        if (!iso) return ""
        var d = new Date(iso)
        return isNaN(d.getTime()) ? iso : Qt.formatDateTime(d, "dd MMM yyyy, hh:mm")
    }
    function query(params) {
        var parts = []
        for (var k in params) {
            var v = params[k]
            if (v !== undefined && v !== null && v !== "")
                parts.push(encodeURIComponent(k) + "=" + encodeURIComponent(v))
        }
        return parts.length ? "?" + parts.join("&") : ""
    }
    // true when every word of the search text occurs somewhere in the given values
    function matches(search, values) {
        var words = String(search || "").toLowerCase().split(/\s+/)
        var hay = values.join(" ").toLowerCase()
        for (var i = 0; i < words.length; ++i)
            if (words[i] && hay.indexOf(words[i]) < 0) return false
        return true
    }
    function options(codes) {
        var out = []
        for (var i = 0; i < (codes || []).length; ++i) out.push({ value: codes[i], label: label(codes[i]) })
        return out
    }
}
