// Service invoices: one parent invoice per crash, locked revisions (V1, V2 ...), approval and
// payment per ledger category, and the 15-day SLA clock (docs/invoice_states.mmd).
#include "ApiServer.h"

#include <QHttpServerRequest>
#include <QJsonDocument>

using Method = QHttpServerRequest::Method;

namespace {

const QStringList kCategories{QStringLiteral("COMPONENT"), QStringLiteral("DEALER_MARGIN"), QStringLiteral("SERVICE"),
    QStringLiteral("TRAVEL"), QStringLiteral("FOOD"), QStringLiteral("ACCOMMODATION"), QStringLiteral("OTHER_EXPENSE"), QStringLiteral("TAX")};

QString money(double v) { return QString::number(v, 'f', 2); }

bool oneOf(const QString &value, std::initializer_list<const char *> options)
{
    for (const char *o : options)
        if (value == QLatin1String(o))
            return true;
    return false;
}

// Row-level security hides other dealers' invoices (and all invoices from customers).
QJsonObject lockInvoice(Ctx &c, qint64 id)
{
    const QJsonObject inv = found(c.db.row(QStringLiteral("SELECT * FROM crash_invoices WHERE invoice_id = ? FOR UPDATE"), {id}), QStringLiteral("Invoice"));
    if (c.body.contains("rowVersion") && c.body.value("rowVersion").toInt() != inv.value("rowVersion").toInt())
        fail(409, QStringLiteral("Someone else changed this invoice. Reload it and try again."));
    return inv;
}

void requireInvoiceStatus(const QJsonObject &inv, std::initializer_list<const char *> allowed)
{
    if (!oneOf(inv.value("status").toString(), allowed))
        fail(409, QStringLiteral("Not possible while the invoice is %1.").arg(inv.value("status").toString()));
}

QJsonObject draftRevision(Ctx &c, qint64 invoiceId)
{
    const QJsonObject rev = c.db.row(QStringLiteral("SELECT * FROM invoice_revisions WHERE invoice_id = ? AND status = 'DRAFT'"), {invoiceId});
    if (rev.isEmpty())
        fail(409, QStringLiteral("This invoice has been submitted and is locked. Start a new revision to change it."));
    return rev;
}

QJsonObject currentRevision(Ctx &c, const QJsonObject &inv)
{
    return c.db.row(QStringLiteral("SELECT * FROM invoice_revisions WHERE invoice_id = ? AND revision_no = ?"),
                    {inv.value("invoiceId").toInteger(), inv.value("currentRevision").toInt()});
}

void setInvoiceStatus(Ctx &c, const QJsonObject &inv, const QString &status, const QString &extraSet = {}, const QString &remarks = {})
{
    const qint64 id = inv.value("invoiceId").toInteger();
    c.db.exec(QStringLiteral("UPDATE crash_invoices SET status = ?::invoice_status, row_version = row_version + 1%1 WHERE invoice_id = ?")
                  .arg(extraSet.isEmpty() ? QString() : QStringLiteral(", ") + extraSet), {status, id});
    c.audit(QStringLiteral("INVOICE_STATUS"), QStringLiteral("invoice"), id, {{"status", inv.value("status")}}, {{"status", status}},
            remarks, inv.value("crashId").toInteger(), id);
}

void approvalRecord(Ctx &c, const QString &entityType, qint64 entityId, const QString &action, const QString &remarks)
{
    c.db.exec(QStringLiteral("INSERT INTO approval_records (entity_type, entity_id, action, actor_id, remarks, key_id) VALUES (?,?,?,?,?,?)"),
              {entityType, entityId, action, c.user.id, remarks.isEmpty() ? QVariant() : QVariant(remarks), bindId(c.user.keyId)});
}

void slaEvent(Ctx &c, qint64 invoiceId, const QString &event, const QString &note = {})
{
    c.db.exec(QStringLiteral("INSERT INTO invoice_sla_events (invoice_id, event, detail) VALUES (?, ?, ?::jsonb)"),
              {invoiceId, event, QString::fromUtf8(QJsonDocument(QJsonObject{{"by", c.user.login}, {"note", note}}).toJson(QJsonDocument::Compact))});
}

void notifyDealer(Ctx &c, const QJsonObject &inv, const QString &event, const QString &title, const QString &body)
{
    const qint64 id = inv.value("invoiceId").toInteger(), dealer = inv.value("dealerId").toInteger();
    const QString key = QStringLiteral("%1:%2:%3:").arg(event).arg(id).arg(inv.value("rowVersion").toInt());
    for (const char *role : {"DEALER_ADMIN", "DEALER_ACCOUNTS"})
        notifyRole(c.db, QLatin1String(role), dealer, event, key, inv.value("crashId").toInteger(), id, title, body);
}

// Claimed amount per ledger category for one revision. Lines Chennai rejected are left out.
// TAX is GST on parts at customer basic price (dealer price + margin) and on service charges.
QHash<QString, double> categoryTotals(Ctx &c, qint64 revisionId, const QString &rejectedService = QStringLiteral("{}"),
                                      const QString &rejectedAllowance = QStringLiteral("{}"))
{
    QSqlQuery q = c.db.exec(QStringLiteral(
        "SELECT 'COMPONENT', coalesce(sum(component_amt), 0) FROM invoice_components WHERE revision_id = ?::bigint"
        " UNION ALL SELECT 'DEALER_MARGIN', coalesce(sum(dealer_margin_amt), 0) FROM invoice_components WHERE revision_id = ?::bigint"
        " UNION ALL SELECT 'SERVICE', coalesce(sum(amount), 0) FROM invoice_service_charges WHERE revision_id = ?::bigint AND line_id <> ALL (?::bigint[])"
        " UNION ALL SELECT category::text, coalesce(sum(amount), 0) FROM invoice_allowances WHERE revision_id = ?::bigint"
        "   AND line_id <> ALL (?::bigint[]) GROUP BY category"
        " UNION ALL SELECT 'TAX', (SELECT coalesce(sum(round((component_amt + dealer_margin_amt) * gst_rate, 2)), 0) FROM invoice_components WHERE revision_id = ?::bigint)"
        "   + (SELECT coalesce(sum(round(amount * gst_rate, 2)), 0) FROM invoice_service_charges WHERE revision_id = ?::bigint AND line_id <> ALL (?::bigint[]))"),
        {revisionId, revisionId, revisionId, rejectedService, revisionId, rejectedAllowance, revisionId, revisionId, rejectedService});
    QHash<QString, double> totals;
    while (q.next())
        totals.insert(q.value(0).toString(), q.value(1).toDouble());
    return totals;
}

QJsonObject totalsJson(const QHash<QString, double> &totals)
{
    QJsonObject out;
    double sum = 0;
    for (const QString &cat : kCategories) {
        out.insert(cat, totals.value(cat));
        sum += totals.value(cat);
    }
    out.insert("total", sum);
    return out;
}

// '{1,2,3}' for a bigint[] parameter, from a JSON array of ids.
QString idArray(const QJsonValue &v)
{
    QStringList ids;
    for (const QJsonValue &id : v.toArray())
        ids << QString::number(id.toInteger());
    return QLatin1Char('{') + ids.join(QLatin1Char(',')) + QLatin1Char('}');
}

// Dhaksha pays in warranty, under AMC and for insurance repairs; the customer pays when the
// drone is out of warranty or the cause is pilot error (decision of 18 Dec 2026).
const char kBillToExpr[] =
    "CASE WHEN cr.warranty_basis = 'OUT_OF_WARRANTY' OR cr.qc_category = 'Pilot Error' THEN 'CUSTOMER' ELSE 'DHAKSHA' END";

// The draft parent invoice of a crash; created on first use (first part recorded, or by accounts).
QJsonObject ensureInvoice(Ctx &c, const QJsonObject &crash)
{
    const qint64 crashId = crash.value("crashId").toInteger();
    QJsonObject inv = c.db.row(QStringLiteral("SELECT * FROM crash_invoices WHERE crash_id = ? FOR UPDATE"), {crashId});
    if (!inv.isEmpty())
        return inv;
    if (!c.user.isDealer() || crash.value("assignedDealerId").toInteger() != c.user.dealerId)
        fail(403, QStringLiteral("Only the dealer assigned to this crash can start its invoice."));
    if (!oneOf(crash.value("status").toString(), {"REPAIR_APPROVED", "PARTS_REQUESTED", "PARTS_AVAILABLE", "REPAIR_IN_PROGRESS",
                                                  "REPAIR_COMPLETED", "CUSTOMER_HANDOVER", "QC_PENDING", "CLOSED"}))
        fail(409, QStringLiteral("The invoice can be started once Chennai has approved the repair."));
    // A dealer with a single SAP vendor code gets it filled in; with several, it is chosen on the invoice.
    QVariant sapCode = jsonBind(c.body.value("sapVendorCode"));
    if (sapCode.isNull()) {
        QSqlQuery codes = c.db.exec(QStringLiteral("SELECT sap_vendor_code FROM dealer_sap_codes WHERE dealer_id = ? AND is_active"), {c.user.dealerId});
        if (codes.size() == 1 && codes.next())
            sapCode = codes.value(0);
    }
    const qint64 id = c.db.scalar(QStringLiteral(
        "INSERT INTO crash_invoices (invoice_no, crash_id, dealer_id, sap_vendor_code, bill_to, dealer_invoice_ref, created_by)"
        " SELECT ?, cr.crash_id, ?, ?, %1, ?, ? FROM crash_reports cr WHERE cr.crash_id = ? RETURNING invoice_id").arg(QLatin1String(kBillToExpr)),
        {c.db.nextDocNo(QStringLiteral("DHK-INV")), c.user.dealerId, sapCode, jsonBind(c.body.value("dealerInvoiceRef")), c.user.id, crashId}).toLongLong();
    c.db.exec(QStringLiteral("INSERT INTO invoice_revisions (invoice_id, revision_no, kind) VALUES (?, 1, 'INITIAL')"), {id});
    c.audit(QStringLiteral("INVOICE_CREATE"), QStringLiteral("invoice"), id, {}, {}, {}, crashId, id);
    return c.db.row(QStringLiteral("SELECT * FROM crash_invoices WHERE invoice_id = ?"), {id});
}

// Component lines of a revision. Dealer price, margin and cost are left out for anyone
// without price.view_dealer (the technician); Dhaksha's cost is for Chennai only.
QJsonArray componentLines(Ctx &c, qint64 revisionId)
{
    QString cols = QStringLiteral("l.line_id, l.revision_id, l.carried_from_line_id, l.component_id, co.material_code, co.description, co.uom,"
                                  " l.qty, l.gst_rate, l.customer_price, l.source_warehouse_id, l.reservation_id, l.stock_status, l.is_supplementary");
    if (c.can("price.view_dealer"))
        cols += QStringLiteral(", l.price_list_id, l.dealer_price, l.dealer_margin_pct, l.dealer_margin_amt, l.component_amt,"
                               " round((l.component_amt + l.dealer_margin_amt) * l.gst_rate, 2) AS gst_amt");
    if (c.can("price.view_dealer") && c.user.isChennai())
        cols += QStringLiteral(", l.procurement_cost");
    return c.db.rows(QStringLiteral("SELECT %1 FROM invoice_components l JOIN components co USING (component_id) WHERE l.revision_id = ? ORDER BY l.line_id").arg(cols),
                     {revisionId});
}

} // namespace

// Invoice status after an approval or a payment, from what is approved and paid per category.
void ApiServer::settleInvoice(Ctx &c, qint64 invoiceId)
{
    const QJsonObject inv = c.db.row(QStringLiteral("SELECT * FROM crash_invoices WHERE invoice_id = ?"), {invoiceId});
    const QString status = inv.value("status").toString();
    if (!oneOf(status, {"APPROVED", "PAYMENT_PROCESSING", "PARTIALLY_PAID", "FULLY_PAID"}))
        return;
    const QJsonObject s = c.db.row(QStringLiteral("SELECT paid, fully_settled FROM invoice_settlement WHERE invoice_id = ?"), {invoiceId});
    QString next = status;
    if (s.value("fullySettled").toBool())
        next = QStringLiteral("FULLY_PAID"); // every category with an approved amount is settled
    else if (s.value("paid").toDouble() > 0)
        next = QStringLiteral("PARTIALLY_PAID");
    else if (status != QLatin1String("APPROVED"))
        next = QStringLiteral("PAYMENT_PROCESSING");
    if (next == status)
        return;
    if (next == QLatin1String("FULLY_PAID")) {
        setInvoiceStatus(c, inv, next, QStringLiteral("fully_paid_at = now()"));
        slaEvent(c, invoiceId, QStringLiteral("CLOCK_STOP"), QStringLiteral("fully paid"));
        notifyDealer(c, inv, QStringLiteral("INVOICE_PAID"), QStringLiteral("Invoice %1 fully paid").arg(inv.value("invoiceNo").toString()),
                     QStringLiteral("Every approved category has been paid."));
    } else {
        // a reversal after full payment re-opens the invoice and the SLA clock
        setInvoiceStatus(c, inv, next, QStringLiteral("fully_paid_at = NULL"));
    }
}

QJsonObject ApiServer::invoiceDetail(Ctx &c, qint64 invoiceId)
{
    QJsonObject inv = found(c.db.row(QStringLiteral(
        "SELECT i.*, d.legal_name AS dealer_name, cr.crash_no, cr.status AS crash_status, cr.warranty_basis, dr.serial_no, dr.model_code,"
        " cu.name AS customer_name, current_date - i.first_submitted_at::date AS age_days"
        " FROM crash_invoices i JOIN dealers d USING (dealer_id) JOIN crash_reports cr ON cr.crash_id = i.crash_id"
        " JOIN drones dr ON dr.drone_id = cr.drone_id JOIN customers cu ON cu.customer_id = cr.customer_id WHERE i.invoice_id = ?"), {invoiceId}),
        QStringLiteral("Invoice"));
    QJsonArray revisions = c.db.rows(QStringLiteral(
        "SELECT r.*, u.full_name AS decided_by_name FROM invoice_revisions r LEFT JOIN users u ON u.user_id = r.decided_by"
        " WHERE r.invoice_id = ? ORDER BY r.revision_no"), {invoiceId});
    for (qsizetype i = 0; i < revisions.size(); ++i) {
        QJsonObject rev = revisions.at(i).toObject();
        const qint64 rid = rev.value("revisionId").toInteger();
        rev.insert("components", componentLines(c, rid));
        // The decision on each service and allowance line is the latest approval record for that line.
        rev.insert("serviceCharges", c.db.rows(QStringLiteral(
            "SELECT l.*, sa.name AS activity_name, round(l.amount * l.gst_rate, 2) AS gst_amt, (SELECT a.action FROM approval_records a"
            " WHERE a.entity_type = 'SERVICE_CHARGE' AND a.entity_id = l.line_id ORDER BY a.approval_id DESC LIMIT 1) AS decision"
            " FROM invoice_service_charges l LEFT JOIN service_activities sa USING (activity_id) WHERE l.revision_id = ? ORDER BY l.line_id"), {rid}));
        rev.insert("allowances", c.db.rows(QStringLiteral(
            "SELECT l.*, (SELECT a.action FROM approval_records a WHERE a.entity_type = 'ALLOWANCE' AND a.entity_id = l.line_id"
            " ORDER BY a.approval_id DESC LIMIT 1) AS decision FROM invoice_allowances l WHERE l.revision_id = ? ORDER BY l.line_id"), {rid}));
        rev.insert("claimed", totalsJson(categoryTotals(c, rid)));
        revisions.replace(i, rev);
    }
    inv.insert("revisions", revisions);
    // crash_invoices was read above under row-level security, so the id is known to be visible.
    inv.insert("categories", c.db.rows(QStringLiteral(
        "SELECT category, approved, paid, approved - paid AS outstanding FROM invoice_category_balances WHERE invoice_id = ? ORDER BY category"), {invoiceId}));
    inv.insert("payments", c.db.rows(QStringLiteral(
        "SELECT p.*, u.full_name AS recorded_by_name FROM payment_transactions p JOIN users u ON u.user_id = p.recorded_by"
        " WHERE p.invoice_id = ? ORDER BY p.payment_id"), {invoiceId}));
    inv.insert("approvals", c.db.rows(QStringLiteral(
        "SELECT a.approval_id, a.entity_type, a.entity_id, a.action, a.acted_at, a.remarks, u.full_name AS actor_name FROM approval_records a"
        " JOIN users u ON u.user_id = a.actor_id WHERE a.entity_type LIKE 'INVOICE_REVISION%'"
        " AND a.entity_id IN (SELECT revision_id FROM invoice_revisions WHERE invoice_id = ?) ORDER BY a.approval_id"), {invoiceId}));
    inv.insert("slaEvents", c.db.rows(QStringLiteral("SELECT id, event, at, detail FROM invoice_sla_events WHERE invoice_id = ? ORDER BY id"), {invoiceId}));
    if (!inv.value("ageDays").isNull()) {
        const bool stopped = oneOf(inv.value("status").toString(), {"FULLY_PAID", "REJECTED"});
        inv.insert("sla", QJsonObject{{"ageDays", inv.value("ageDays")}, {"targetDays", m_slaTargetDays},
                                      {"band", stopped ? QStringLiteral("GREEN") : slaBand(inv.value("ageDays").toInt())}, {"running", !stopped}});
    }
    return inv;
}

void ApiServer::registerInvoiceRoutes()
{
    // ---- parts used on a crash (technician or dealer admin) -----------------------
    // Each part is a component line on the crash's draft invoice, priced from the approved
    // price list in force, and tied to the stock movement that reserves or consumes it.
    static const auto dealerCrash = [](Ctx &c, qint64 crashId) {
        c.need("inventory.consume");
        const QJsonObject crash = found(c.db.row(QStringLiteral("SELECT * FROM crash_reports WHERE crash_id = ? FOR UPDATE"), {crashId}), QStringLiteral("Crash"));
        if (!c.user.isDealer() || crash.value("assignedDealerId").toInteger() != c.user.dealerId)
            fail(403, QStringLiteral("Only the dealer assigned to this crash records its parts."));
        return crash;
    };
    static const auto draftLine = [](Ctx &c, const QJsonObject &inv, qint64 lineId) {
        const QJsonObject rev = draftRevision(c, inv.value("invoiceId").toInteger());
        const QJsonObject line = c.db.row(QStringLiteral("SELECT * FROM invoice_components WHERE line_id = ? AND revision_id = ? FOR UPDATE"),
                                          {lineId, rev.value("revisionId").toInteger()});
        return found(line, QStringLiteral("Part line"));
    };

    m_http.route("/api/crashes/<arg>/parts", Method::Get, [this](qint64 crashId, const QHttpServerRequest &r) {
        return api(r, [crashId](Ctx &c) {
            c.needAny({"inventory.consume", "invoice.prepare", "invoice.verify", "invoice.approve"});
            const QJsonObject rev = c.db.row(QStringLiteral(
                "SELECT r.revision_id, r.status FROM invoice_revisions r JOIN crash_invoices i USING (invoice_id)"
                " WHERE i.crash_id = ? ORDER BY r.revision_no DESC LIMIT 1"), {crashId});
            return QJsonObject{{"editable", rev.value("status").toString() == QLatin1String("DRAFT")},
                               {"parts", rev.isEmpty() ? QJsonArray() : componentLines(c, rev.value("revisionId").toInteger())}};
        });
    });

    m_http.route("/api/crashes/<arg>/parts", Method::Post, [this](qint64 crashId, const QHttpServerRequest &r) {
        return api(r, [this, crashId](Ctx &c) {
            const QJsonObject crash = dealerCrash(c, crashId);
            const QJsonObject inv = ensureInvoice(c, crash);
            const qint64 invoiceId = inv.value("invoiceId").toInteger();
            const QJsonObject rev = draftRevision(c, invoiceId);
            const qint64 comp = c.num("componentId"), wh = c.num("warehouseId");
            const double qty = c.body.value("qty").toDouble();
            const QString action = c.str("action").isEmpty() ? QStringLiteral("RESERVE") : c.str("action");
            if (!(qty > 0) || !oneOf(action, {"RESERVE", "CONSUME"}))
                fail(400, QStringLiteral("Give a quantity above zero and an action: RESERVE or CONSUME."));
            const QString ownership = c.str("ownership");
            if (!oneOf(ownership, {"DEALER_OWNED", "CONSIGNMENT"}))
                fail(400, QStringLiteral("Say whose stock is used: DEALER_OWNED or CONSIGNMENT."));
            warehouseFor(c, wh);
            // Price snapshot: later price changes never alter this line.
            const int inserted = c.db.exec(QStringLiteral(
                "INSERT INTO invoice_components (revision_id, component_id, price_list_id, qty, procurement_cost, dealer_price, dealer_margin_pct,"
                " gst_rate, customer_price, source_warehouse_id, is_supplementary)"
                " SELECT ?, cp.component_id, cp.price_list_id, ?::numeric, cp.procurement_cost, cp.dealer_price, cp.dealer_margin_pct, cp.gst_rate,"
                " cp.customer_basic_price, ?, ?::boolean FROM component_prices cp JOIN price_lists p USING (price_list_id)"
                " WHERE cp.component_id = ? AND p.status = 'APPROVED' AND p.effective_from <= current_date"
                " AND (p.effective_to IS NULL OR p.effective_to >= current_date) ORDER BY p.effective_from DESC, p.price_list_id DESC LIMIT 1"),
                {rev.value("revisionId").toInteger(), QString::number(qty, 'f', 3), wh, rev.value("kind").toString() == QLatin1String("SUPPLEMENTARY"), comp})
                .numRowsAffected();
            if (inserted != 1)
                fail(409, QStringLiteral("This part has no price in an approved price list, so it cannot be invoiced yet."));
            const qint64 lineId = c.db.scalar(QStringLiteral("SELECT max(line_id) FROM invoice_components WHERE revision_id = ? AND component_id = ?"),
                                              {rev.value("revisionId").toInteger(), comp}).toLongLong();
            const QVariantMap refs{{"crash_id", crashId}, {"invoice_id", invoiceId}};
            if (action == QLatin1String("RESERVE")) {
                const qint64 reservation = c.db.scalar(QStringLiteral(
                    "INSERT INTO stock_reservations (warehouse_id, component_id, ownership, qty, invoice_component_id)"
                    " VALUES (?, ?, ?::stock_ownership, ?::numeric, ?) RETURNING reservation_id"),
                    {wh, comp, ownership, QString::number(qty, 'f', 3), lineId}).toLongLong();
                QVariantMap withRes = refs;
                withRes.insert("reservation_id", reservation);
                postStock(c, QStringLiteral("RESERVE"), wh, comp, ownership, QStringLiteral("RESERVED"), qty, withRes, {}, c.str("clientRef"));
                c.db.exec(QStringLiteral("UPDATE invoice_components SET reservation_id = ?, stock_status = 'RESERVED' WHERE line_id = ?"), {reservation, lineId});
            } else {
                postStock(c, QStringLiteral("CONSUME"), wh, comp, ownership, QStringLiteral("PHYSICAL"), -qty, refs, {}, c.str("clientRef"));
                c.db.exec(QStringLiteral("UPDATE invoice_components SET stock_status = 'CONSUMED' WHERE line_id = ?"), {lineId});
            }
            c.audit(QStringLiteral("PART_") + action, QStringLiteral("invoice_component"), lineId, {}, c.body, {}, crashId, invoiceId);
            c.status = 201;
            return QJsonObject{{"invoiceId", invoiceId}, {"parts", componentLines(c, rev.value("revisionId").toInteger())}};
        });
    });

    // A reserved part is fitted: it leaves the reserved and the physical stock together.
    m_http.route("/api/crashes/<arg>/parts/<arg>/consume", Method::Post, [this](qint64 crashId, qint64 lineId, const QHttpServerRequest &r) {
        return api(r, [this, crashId, lineId](Ctx &c) {
            dealerCrash(c, crashId);
            const QJsonObject inv = found(c.db.row(QStringLiteral("SELECT * FROM crash_invoices WHERE crash_id = ? FOR UPDATE"), {crashId}), QStringLiteral("Invoice"));
            const QJsonObject line = draftLine(c, inv, lineId);
            if (line.value("stockStatus").toString() != QLatin1String("RESERVED"))
                fail(409, QStringLiteral("Only a reserved part can be marked as used."));
            const QJsonObject res = c.db.row(QStringLiteral("SELECT * FROM stock_reservations WHERE reservation_id = ? FOR UPDATE"), {line.value("reservationId").toInteger()});
            const qint64 wh = res.value("warehouseId").toInteger(), comp = res.value("componentId").toInteger();
            const double qty = res.value("qty").toDouble();
            const QVariantMap refs{{"crash_id", crashId}, {"invoice_id", inv.value("invoiceId").toInteger()}, {"reservation_id", res.value("reservationId").toInteger()}};
            postStock(c, QStringLiteral("CONSUME"), wh, comp, res.value("ownership").toString(), QStringLiteral("RESERVED"), -qty, refs);
            postStock(c, QStringLiteral("CONSUME"), wh, comp, res.value("ownership").toString(), QStringLiteral("PHYSICAL"), -qty, refs, {}, c.str("clientRef"));
            c.db.exec(QStringLiteral("UPDATE stock_reservations SET status = 'CONSUMED' WHERE reservation_id = ?"), {res.value("reservationId").toInteger()});
            c.db.exec(QStringLiteral("UPDATE invoice_components SET stock_status = 'CONSUMED' WHERE line_id = ?"), {lineId});
            c.audit(QStringLiteral("PART_CONSUME"), QStringLiteral("invoice_component"), lineId, {}, {}, {}, crashId, inv.value("invoiceId").toInteger());
            return QJsonObject{{"parts", componentLines(c, line.value("revisionId").toInteger())}};
        });
    });

    // Remove a part line from the draft. A reservation is released. For a part already marked
    // as used, ?returnStock=1 puts it back into stock; without it the stock stays consumed
    // (the part was used but is not being claimed).
    m_http.route("/api/crashes/<arg>/parts/<arg>", Method::Delete, [this](qint64 crashId, qint64 lineId, const QHttpServerRequest &r) {
        return api(r, [this, crashId, lineId](Ctx &c) {
            dealerCrash(c, crashId);
            const QJsonObject inv = found(c.db.row(QStringLiteral("SELECT * FROM crash_invoices WHERE crash_id = ? FOR UPDATE"), {crashId}), QStringLiteral("Invoice"));
            const QJsonObject line = draftLine(c, inv, lineId);
            const qint64 invoiceId = inv.value("invoiceId").toInteger(), comp = line.value("componentId").toInteger();
            const QString status = line.value("stockStatus").toString();
            const QJsonObject res = c.db.row(QStringLiteral("SELECT * FROM stock_reservations WHERE reservation_id = ? FOR UPDATE"), {line.value("reservationId").toInteger()});
            QVariantMap refs{{"crash_id", crashId}, {"invoice_id", invoiceId}};
            if (!res.isEmpty())
                refs.insert("reservation_id", res.value("reservationId").toInteger());
            if (status == QLatin1String("RESERVED")) {
                postStock(c, QStringLiteral("UNRESERVE"), res.value("warehouseId").toInteger(), comp, res.value("ownership").toString(),
                          QStringLiteral("RESERVED"), -res.value("qty").toDouble(), refs);
                c.db.exec(QStringLiteral("UPDATE stock_reservations SET status = 'RELEASED' WHERE reservation_id = ?"), {res.value("reservationId").toInteger()});
            } else if (status == QLatin1String("CONSUMED") && c.q("returnStock") == QLatin1String("1")) {
                // The ownership of the consumed stock is on its ledger row.
                const QJsonObject used = c.db.row(QStringLiteral(
                    "SELECT warehouse_id, ownership FROM inventory_transactions WHERE invoice_id = ? AND component_id = ? AND txn_type = 'CONSUME'"
                    " AND bucket = 'PHYSICAL' ORDER BY txn_id DESC LIMIT 1"), {invoiceId, comp});
                if (used.isEmpty())
                    fail(409, QStringLiteral("The stock movement for this part was not found."));
                postStock(c, QStringLiteral("RETURN"), used.value("warehouseId").toInteger(), comp, used.value("ownership").toString(),
                          QStringLiteral("PHYSICAL"), line.value("qty").toDouble(), refs, QStringLiteral("Part not used; returned to stock"));
            }
            c.db.exec(QStringLiteral("UPDATE stock_reservations SET invoice_component_id = NULL WHERE invoice_component_id = ?"), {lineId});
            c.db.exec(QStringLiteral("UPDATE invoice_components SET carried_from_line_id = NULL WHERE carried_from_line_id = ?"), {lineId});
            c.db.exec(QStringLiteral("DELETE FROM invoice_components WHERE line_id = ?"), {lineId});
            c.audit(QStringLiteral("PART_REMOVE"), QStringLiteral("invoice_component"), lineId, line, {}, {}, crashId, invoiceId);
            return QJsonObject{{"parts", componentLines(c, line.value("revisionId").toInteger())}};
        });
    });

    // ---- invoices ---------------------------------------------------------------
    static const auto canSeeInvoices = [](Ctx &c) {
        c.needAny({"invoice.prepare", "invoice.verify", "invoice.approve", "payment.record", "payment.view_own", "report.view"});
    };
    static const auto dealerInvoice = [](Ctx &c, qint64 id) {
        c.need("invoice.prepare");
        if (!c.user.isDealer())
            fail(403, QStringLiteral("Invoices are prepared from a dealer login."));
        return lockInvoice(c, id);
    };

    // Open invoices carry their SLA day count and band; ?open=1 lists only those still running,
    // ?band=RED filters by band (the SLA board).
    m_http.route("/api/invoices", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [this](Ctx &c) {
            canSeeInvoices(c);
            const QVariant status = jsonBind(c.q("status")), dealer = bindId(c.q("dealerId").toLongLong());
            // crash_invoices comes first so row-level security applies before the settlement view is joined
            const QJsonArray all = c.db.rows(QStringLiteral(
                "SELECT i.invoice_id, i.invoice_no, i.crash_id, cr.crash_no, i.dealer_id, d.legal_name AS dealer_name, i.sap_vendor_code, i.bill_to,"
                " i.status, i.current_revision, i.first_submitted_at, i.approved_at, i.fully_paid_at, i.row_version,"
                " current_date - i.first_submitted_at::date AS age_days, s.approved, s.paid, s.outstanding"
                " FROM crash_invoices i JOIN dealers d USING (dealer_id) JOIN crash_reports cr ON cr.crash_id = i.crash_id"
                " JOIN invoice_settlement s USING (invoice_id)"
                " WHERE (?::text IS NULL OR i.status = ?::invoice_status) AND (?::bigint IS NULL OR i.dealer_id = ?::bigint)"
                " AND (NOT ?::boolean OR (i.first_submitted_at IS NOT NULL AND i.status NOT IN ('FULLY_PAID', 'REJECTED')))"
                " ORDER BY i.first_submitted_at NULLS LAST, i.invoice_id LIMIT 1000"),
                {status, status, dealer, dealer, c.q("open") == QLatin1String("1")});
            QJsonArray out;
            for (const QJsonValue &v : all) {
                QJsonObject inv = v.toObject();
                if (!inv.value("ageDays").isNull()) {
                    const bool stopped = oneOf(inv.value("status").toString(), {"FULLY_PAID", "REJECTED"});
                    inv.insert("slaBand", stopped ? QStringLiteral("GREEN") : slaBand(inv.value("ageDays").toInt()));
                }
                if (c.q("band").isEmpty() || inv.value("slaBand").toString() == c.q("band"))
                    out.append(inv);
            }
            return QJsonObject{{"invoices", out}, {"slaTargetDays", m_slaTargetDays}};
        });
    });

    m_http.route("/api/invoices/<arg>", Method::Get, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            canSeeInvoices(c);
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });

    // Dealer accounts can start the invoice before any part is recorded (service-only repairs).
    m_http.route("/api/invoices", Method::Post, [this](const QHttpServerRequest &r) {
        return api(r, [this](Ctx &c) {
            c.need("invoice.prepare");
            const QJsonObject crash = found(c.db.row(QStringLiteral("SELECT * FROM crash_reports WHERE crash_id = ? FOR UPDATE"), {c.num("crashId")}), QStringLiteral("Crash"));
            if (c.db.scalar(QStringLiteral("SELECT 1 FROM crash_invoices WHERE crash_id = ?"), {c.num("crashId")}).isValid())
                fail(409, QStringLiteral("This crash already has its invoice. Corrections are made as revisions of that invoice."));
            const QJsonObject inv = ensureInvoice(c, crash);
            c.status = 201;
            return QJsonObject{{"invoice", invoiceDetail(c, inv.value("invoiceId").toInteger())}};
        });
    });

    // Header fields: which of the dealer's SAP codes the invoice is raised under, and the
    // dealer's own GST invoice number. The SAP code is fixed once the invoice is submitted.
    m_http.route("/api/invoices/<arg>", Method::Put, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            const QJsonObject inv = dealerInvoice(c, id);
            draftRevision(c, id);
            if (c.body.contains("sapVendorCode")) {
                requireInvoiceStatus(inv, {"DRAFT"});
                if (!c.db.scalar(QStringLiteral("SELECT 1 FROM dealer_sap_codes WHERE dealer_id = ? AND sap_vendor_code = ? AND is_active"),
                                 {inv.value("dealerId").toInteger(), c.str("sapVendorCode")}).isValid())
                    fail(400, QStringLiteral("That SAP vendor code is not one of this dealer's active codes."));
                c.db.exec(QStringLiteral("UPDATE crash_invoices SET sap_vendor_code = ? WHERE invoice_id = ?"), {c.str("sapVendorCode"), id});
            }
            if (c.body.contains("dealerInvoiceRef"))
                c.db.exec(QStringLiteral("UPDATE crash_invoices SET dealer_invoice_ref = ? WHERE invoice_id = ?"), {jsonBind(c.body.value("dealerInvoiceRef")), id});
            c.db.exec(QStringLiteral("UPDATE crash_invoices SET row_version = row_version + 1 WHERE invoice_id = ?"), {id});
            c.audit(QStringLiteral("INVOICE_EDIT"), QStringLiteral("invoice"), id, {}, c.body, {}, inv.value("crashId").toInteger(), id);
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });

    // Service charges and allowances vary per job: the dealer enters each amount and Chennai
    // approves it line by line (decision of 18 Dec 2026).
    m_http.route("/api/invoices/<arg>/service-charges", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            const QJsonObject inv = dealerInvoice(c, id);
            const QJsonObject rev = draftRevision(c, id);
            if (!c.body.contains("amount") || !c.body.contains("gstRate"))
                fail(400, QStringLiteral("Enter the amount and the GST rate (for example 0.18)."));
            const QJsonObject line = insertRow(c.db, QStringLiteral("invoice_service_charges"),
                {{"chargeType", "charge_type", "text"}, {"activityId", "activity_id", "bigint"}, {"hours", "hours", "numeric"},
                 {"amount", "amount", "numeric"}, {"gstRate", "gst_rate", "numeric"}, {"note", "note", "text"}},
                c.body, {{"revision_id", rev.value("revisionId").toInteger()}});
            c.audit(QStringLiteral("SERVICE_CHARGE_ADD"), QStringLiteral("invoice"), id, {}, line, {}, inv.value("crashId").toInteger(), id);
            c.status = 201;
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });
    m_http.route("/api/invoices/<arg>/service-charges/<arg>", Method::Delete, [this](qint64 id, qint64 lineId, const QHttpServerRequest &r) {
        return api(r, [this, id, lineId](Ctx &c) {
            const QJsonObject inv = dealerInvoice(c, id);
            const QJsonObject rev = draftRevision(c, id);
            if (c.db.exec(QStringLiteral("DELETE FROM invoice_service_charges WHERE line_id = ? AND revision_id = ?"),
                          {lineId, rev.value("revisionId").toInteger()}).numRowsAffected() != 1)
                fail(404, QStringLiteral("Line not found."));
            c.audit(QStringLiteral("SERVICE_CHARGE_REMOVE"), QStringLiteral("invoice"), id, {{"lineId", lineId}}, {}, {}, inv.value("crashId").toInteger(), id);
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });
    m_http.route("/api/invoices/<arg>/allowances", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            const QJsonObject inv = dealerInvoice(c, id);
            const QJsonObject rev = draftRevision(c, id);
            if (!c.body.contains("amount"))
                fail(400, QStringLiteral("Enter the amount."));
            const QJsonObject line = insertRow(c.db, QStringLiteral("invoice_allowances"),
                {{"category", "category", "ledger_category"}, {"amount", "amount", "numeric"}, {"expenseDate", "expense_date", "date"},
                 {"km", "km", "numeric"}, {"note", "note", "text"}},
                c.body, {{"revision_id", rev.value("revisionId").toInteger()}});
            c.audit(QStringLiteral("ALLOWANCE_ADD"), QStringLiteral("invoice"), id, {}, line, {}, inv.value("crashId").toInteger(), id);
            c.status = 201;
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });
    m_http.route("/api/invoices/<arg>/allowances/<arg>", Method::Delete, [this](qint64 id, qint64 lineId, const QHttpServerRequest &r) {
        return api(r, [this, id, lineId](Ctx &c) {
            const QJsonObject inv = dealerInvoice(c, id);
            const QJsonObject rev = draftRevision(c, id);
            if (c.db.exec(QStringLiteral("DELETE FROM invoice_allowances WHERE line_id = ? AND revision_id = ?"),
                          {lineId, rev.value("revisionId").toInteger()}).numRowsAffected() != 1)
                fail(404, QStringLiteral("Line not found."));
            c.audit(QStringLiteral("ALLOWANCE_REMOVE"), QStringLiteral("invoice"), id, {{"lineId", lineId}}, {}, {}, inv.value("crashId").toInteger(), id);
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });

    // Submit the draft revision. From here its lines are locked. The first submission starts
    // the 15-day clock; later revisions never move it.
    m_http.route("/api/invoices/<arg>/submit", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            const QJsonObject inv = dealerInvoice(c, id);
            const QJsonObject rev = draftRevision(c, id);
            const qint64 rid = rev.value("revisionId").toInteger();
            const QString kind = rev.value("kind").toString();
            requireInvoiceStatus(inv, {kind == QLatin1String("INITIAL") ? "DRAFT" : kind == QLatin1String("REVISED") ? "CLARIFICATION_REQUIRED" : "APPROVED"});
            const QJsonObject check = c.db.row(QStringLiteral(
                "SELECT (SELECT count(*) FROM invoice_components WHERE revision_id = ?::bigint) + (SELECT count(*) FROM invoice_service_charges WHERE revision_id = ?::bigint)"
                " + (SELECT count(*) FROM invoice_allowances WHERE revision_id = ?::bigint) AS lines,"
                " (SELECT count(*) FROM invoice_components WHERE revision_id = ?::bigint AND stock_status <> 'CONSUMED') AS not_consumed,"
                " (SELECT status::text FROM crash_reports WHERE crash_id = ?::bigint) AS crash_status,"
                " (SELECT count(*) FROM dealer_sap_codes WHERE dealer_id = ?::bigint AND is_active) AS sap_codes"),
                {rid, rid, rid, rid, inv.value("crashId").toInteger(), inv.value("dealerId").toInteger()});
            if (check.value("lines").toInt() == 0)
                fail(400, QStringLiteral("The invoice has no lines."));
            if (check.value("notConsumed").toInt() > 0)
                fail(409, QStringLiteral("Some parts are only reserved. Mark each part as used (or remove it) before submitting."));
            if (!oneOf(check.value("crashStatus").toString(), {"REPAIR_COMPLETED", "CUSTOMER_HANDOVER", "QC_PENDING", "CLOSED"}))
                fail(409, QStringLiteral("The invoice can be submitted once the repair is completed."));
            if (check.value("sapCodes").toInt() > 0 && inv.value("sapVendorCode").isNull())
                fail(400, QStringLiteral("Choose the SAP vendor code this invoice is raised under."));

            const bool first = inv.value("firstSubmittedAt").isNull();
            // An earlier revision that was never approved is replaced by this one; it stays stored and locked.
            c.db.exec(QStringLiteral("UPDATE invoice_revisions SET status = 'SUPERSEDED' WHERE invoice_id = ? AND revision_id <> ?"
                                     " AND status IN ('SUBMITTED', 'CLARIFICATION_REQUIRED')"), {id, rid});
            c.db.exec(QStringLiteral("UPDATE invoice_revisions SET status = 'SUBMITTED', submitted_at = now(), locked = true WHERE revision_id = ?"), {rid});
            if (first) // who is billed is settled at first submission, from the crash's warranty basis and QC category
                c.db.exec(QStringLiteral("UPDATE crash_invoices i SET bill_to = %1 FROM crash_reports cr WHERE cr.crash_id = i.crash_id AND i.invoice_id = ?")
                              .arg(QLatin1String(kBillToExpr)), {id});
            setInvoiceStatus(c, inv, kind == QLatin1String("REVISED") ? QStringLiteral("VERIFICATION_PENDING") : QStringLiteral("SUBMITTED"),
                             QStringLiteral("current_revision = %1, first_submitted_at = coalesce(first_submitted_at, now())").arg(rev.value("revisionNo").toInt()),
                             c.str("remarks"));
            approvalRecord(c, QStringLiteral("INVOICE_REVISION"), rid, first ? QStringLiteral("SUBMIT") : QStringLiteral("RESUBMIT"), c.str("remarks"));
            if (first)
                slaEvent(c, id, QStringLiteral("CLOCK_START"), QStringLiteral("V1 submitted"));
            else if (kind == QLatin1String("REVISED"))
                slaEvent(c, id, QStringLiteral("CLARIFICATION_BACK"), QStringLiteral("V%1 submitted").arg(rev.value("revisionNo").toInt()));
            for (const char *role : {"CHN_SERVICE_MANAGER", "CHN_FINANCE_MANAGER"})
                notifyRole(c.db, QLatin1String(role), 0, QStringLiteral("INVOICE_SUBMITTED"), QStringLiteral("INVOICE_SUBMITTED:%1:").arg(rid),
                           inv.value("crashId").toInteger(), id, QStringLiteral("Invoice %1 V%2 submitted").arg(inv.value("invoiceNo").toString()).arg(rev.value("revisionNo").toInt()),
                           QStringLiteral("Waiting for verification."));
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });

    // A correction (after a clarification request) or extra work (after approval) is a new
    // revision of the same invoice. It starts as a copy of the current revision's lines.
    m_http.route("/api/invoices/<arg>/revisions", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            const QJsonObject inv = dealerInvoice(c, id);
            requireInvoiceStatus(inv, {"CLARIFICATION_REQUIRED", "APPROVED"});
            if (c.str("reason").isEmpty())
                fail(400, QStringLiteral("Say why a new revision is needed."));
            if (c.db.scalar(QStringLiteral("SELECT 1 FROM invoice_revisions WHERE invoice_id = ? AND status = 'DRAFT'"), {id}).isValid())
                fail(409, QStringLiteral("A draft revision already exists."));
            const QJsonObject cur = currentRevision(c, inv);
            const qint64 from = cur.value("revisionId").toInteger();
            const QString kind = inv.value("status").toString() == QLatin1String("APPROVED") ? QStringLiteral("SUPPLEMENTARY") : QStringLiteral("REVISED");
            const qint64 rid = c.db.scalar(QStringLiteral(
                "INSERT INTO invoice_revisions (invoice_id, revision_no, kind, reason) SELECT ?, max(revision_no) + 1, ?::revision_kind, ?"
                " FROM invoice_revisions WHERE invoice_id = ? RETURNING revision_id"), {id, kind, c.str("reason"), id}).toLongLong();
            c.db.exec(QStringLiteral(
                "INSERT INTO invoice_components (revision_id, carried_from_line_id, component_id, price_list_id, qty, procurement_cost, dealer_price,"
                " dealer_margin_pct, gst_rate, customer_price, source_warehouse_id, reservation_id, stock_status, is_supplementary)"
                " SELECT ?, line_id, component_id, price_list_id, qty, procurement_cost, dealer_price, dealer_margin_pct, gst_rate, customer_price,"
                " source_warehouse_id, reservation_id, stock_status, is_supplementary FROM invoice_components WHERE revision_id = ? ORDER BY line_id"), {rid, from});
            c.db.exec(QStringLiteral("INSERT INTO invoice_service_charges (revision_id, charge_type, activity_id, hours, amount, gst_rate, note)"
                                     " SELECT ?, charge_type, activity_id, hours, amount, gst_rate, note FROM invoice_service_charges WHERE revision_id = ? ORDER BY line_id"), {rid, from});
            c.db.exec(QStringLiteral("INSERT INTO invoice_allowances (revision_id, category, amount, expense_date, km, attachment_id, note)"
                                     " SELECT ?, category, amount, expense_date, km, attachment_id, note FROM invoice_allowances WHERE revision_id = ? ORDER BY line_id"), {rid, from});
            c.audit(QStringLiteral("REVISION_CREATE"), QStringLiteral("invoice"), id, {}, {{"kind", kind}, {"reason", c.str("reason")}}, {}, inv.value("crashId").toInteger(), id);
            c.status = 201;
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });

    // ---- Chennai verification -----------------------------------------------------
    m_http.route("/api/invoices/<arg>/start-verification", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.needAny({"invoice.verify", "invoice.approve"});
            const QJsonObject inv = lockInvoice(c, id);
            requireInvoiceStatus(inv, {"SUBMITTED"});
            setInvoiceStatus(c, inv, QStringLiteral("VERIFICATION_PENDING"), QStringLiteral("verification_started_at = now()"));
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });

    // Technical verification by the service manager; finance cannot approve before it.
    m_http.route("/api/invoices/<arg>/verify", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.need("invoice.verify");
            const QJsonObject inv = lockInvoice(c, id);
            requireInvoiceStatus(inv, {"VERIFICATION_PENDING"});
            const QJsonObject rev = currentRevision(c, inv);
            approvalRecord(c, QStringLiteral("INVOICE_REVISION_TECHNICAL"), rev.value("revisionId").toInteger(), QStringLiteral("APPROVE"), c.str("remarks"));
            c.audit(QStringLiteral("INVOICE_VERIFY"), QStringLiteral("invoice"), id, {}, {}, c.str("remarks"), inv.value("crashId").toInteger(), id);
            notifyRole(c.db, QStringLiteral("CHN_FINANCE_MANAGER"), 0, QStringLiteral("INVOICE_VERIFIED"), QStringLiteral("INVOICE_VERIFIED:%1:").arg(rev.value("revisionId").toInteger()),
                       inv.value("crashId").toInteger(), id, QStringLiteral("Invoice %1 technically verified").arg(inv.value("invoiceNo").toString()),
                       QStringLiteral("Ready for financial approval."));
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });

    // Ask the dealer a question. The clock keeps running; the waiting time is recorded.
    m_http.route("/api/invoices/<arg>/clarify", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.needAny({"invoice.verify", "invoice.approve"});
            const QJsonObject inv = lockInvoice(c, id);
            requireInvoiceStatus(inv, {"VERIFICATION_PENDING"});
            if (c.str("remarks").isEmpty())
                fail(400, QStringLiteral("Write what needs to be clarified."));
            const QJsonObject rev = currentRevision(c, inv);
            c.db.exec(QStringLiteral("UPDATE invoice_revisions SET status = 'CLARIFICATION_REQUIRED' WHERE revision_id = ?"), {rev.value("revisionId").toInteger()});
            approvalRecord(c, QStringLiteral("INVOICE_REVISION"), rev.value("revisionId").toInteger(), QStringLiteral("CLARIFY"), c.str("remarks"));
            setInvoiceStatus(c, inv, QStringLiteral("CLARIFICATION_REQUIRED"), {}, c.str("remarks"));
            slaEvent(c, id, QStringLiteral("CLARIFICATION_OUT"), c.str("remarks"));
            notifyDealer(c, inv, QStringLiteral("INVOICE_CLARIFICATION"), QStringLiteral("Invoice %1: clarification needed").arg(inv.value("invoiceNo").toString()), c.str("remarks"));
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });

    // The dealer answers without changing the invoice. (To change it, submit a new revision.)
    m_http.route("/api/invoices/<arg>/answer", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            const QJsonObject inv = dealerInvoice(c, id);
            requireInvoiceStatus(inv, {"CLARIFICATION_REQUIRED"});
            if (c.str("remarks").isEmpty())
                fail(400, QStringLiteral("Write your answer."));
            if (c.db.scalar(QStringLiteral("SELECT 1 FROM invoice_revisions WHERE invoice_id = ? AND status = 'DRAFT'"), {id}).isValid())
                fail(409, QStringLiteral("A new revision has been started. Submit that revision instead."));
            const QJsonObject rev = currentRevision(c, inv);
            c.db.exec(QStringLiteral("UPDATE invoice_revisions SET status = 'SUBMITTED' WHERE revision_id = ?"), {rev.value("revisionId").toInteger()});
            approvalRecord(c, QStringLiteral("INVOICE_REVISION"), rev.value("revisionId").toInteger(), QStringLiteral("RESUBMIT"), c.str("remarks"));
            setInvoiceStatus(c, inv, QStringLiteral("VERIFICATION_PENDING"), {}, c.str("remarks"));
            slaEvent(c, id, QStringLiteral("CLARIFICATION_BACK"), c.str("remarks"));
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });

    // Financial approval. Parts are approved at their priced amounts; each service charge and
    // allowance line is approved unless listed as rejected; any category can be approved for
    // less than claimed. What is written is the change against earlier approvals, so later
    // revisions add to (or reduce) the approved amounts without rewriting history.
    m_http.route("/api/invoices/<arg>/approve", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.need("invoice.approve");
            const QJsonObject inv = lockInvoice(c, id);
            requireInvoiceStatus(inv, {"VERIFICATION_PENDING"});
            const QJsonObject rev = currentRevision(c, inv);
            const qint64 rid = rev.value("revisionId").toInteger();
            if (!c.db.scalar(QStringLiteral("SELECT 1 FROM approval_records WHERE entity_type = 'INVOICE_REVISION_TECHNICAL' AND entity_id = ? AND action = 'APPROVE'"), {rid}).isValid())
                fail(409, QStringLiteral("The service manager has not yet verified this revision."));
            const QString rejService = idArray(c.body.value("rejectServiceChargeIds")), rejAllowance = idArray(c.body.value("rejectAllowanceIds"));
            for (const auto &[table, type, rejected] : {std::tuple{"invoice_service_charges", "SERVICE_CHARGE", rejService},
                                                         std::tuple{"invoice_allowances", "ALLOWANCE", rejAllowance}})
                c.db.exec(QStringLiteral("INSERT INTO approval_records (entity_type, entity_id, action, actor_id, key_id)"
                                         " SELECT ?::text, line_id, CASE WHEN line_id = ANY (?::bigint[]) THEN 'REJECT' ELSE 'APPROVE' END, ?::bigint, ?::bigint"
                                         " FROM %1 WHERE revision_id = ?::bigint ORDER BY line_id").arg(QLatin1String(table)),
                          {QLatin1String(type), rejected, c.user.id, bindId(c.user.keyId), rid});

            QHash<QString, double> approved = categoryTotals(c, rid, rejService, rejAllowance);
            const QJsonObject overrides = c.body.value("amounts").toObject();
            for (auto it = overrides.begin(); it != overrides.end(); ++it) {
                if (!kCategories.contains(it.key()))
                    fail(400, QStringLiteral("Unknown category %1.").arg(it.key()));
                const double amount = it.value().toDouble(-1);
                if (amount < 0 || amount > approved.value(it.key()) + 0.005)
                    fail(400, QStringLiteral("%1: the approved amount must be between zero and the amount claimed (%2).").arg(it.key(), money(approved.value(it.key()))));
                if (amount < approved.value(it.key()) - 0.005 && c.str("remarks").isEmpty())
                    fail(400, QStringLiteral("Give the reason for approving less than claimed."));
                approved.insert(it.key(), amount);
            }
            QHash<QString, QPair<double, double>> before; // category -> (approved so far, paid so far)
            QSqlQuery q = c.db.exec(QStringLiteral("SELECT category::text, approved, paid FROM invoice_category_balances WHERE invoice_id = ?"), {id});
            while (q.next())
                before.insert(q.value(0).toString(), {q.value(1).toDouble(), q.value(2).toDouble()});
            for (const QString &cat : kCategories) {
                if (approved.value(cat) < before.value(cat).second - 0.005)
                    fail(409, QStringLiteral("%1: more than this has already been paid.").arg(cat));
                const double delta = approved.value(cat) - before.value(cat).first;
                if (qAbs(delta) >= 0.005)
                    c.db.exec(QStringLiteral("INSERT INTO invoice_approved_amounts (invoice_id, revision_id, category, amount, approved_by)"
                                             " VALUES (?, ?, ?::ledger_category, ?::numeric, ?)"), {id, rid, cat, money(delta), c.user.id});
            }
            c.db.exec(QStringLiteral("UPDATE invoice_revisions SET status = 'SUPERSEDED' WHERE invoice_id = ? AND status = 'APPROVED' AND revision_id <> ?"), {id, rid});
            c.db.exec(QStringLiteral("UPDATE invoice_revisions SET status = 'APPROVED', decided_at = now(), decided_by = ? WHERE revision_id = ?"), {c.user.id, rid});
            approvalRecord(c, QStringLiteral("INVOICE_REVISION"), rid, QStringLiteral("APPROVE"), c.str("remarks"));
            setInvoiceStatus(c, inv, QStringLiteral("APPROVED"), QStringLiteral("approved_at = now()"), c.str("remarks"));
            settleInvoice(c, id); // earlier payments (before a supplementary revision) still count
            notifyDealer(c, inv, QStringLiteral("INVOICE_APPROVED"), QStringLiteral("Invoice %1 approved").arg(inv.value("invoiceNo").toString()),
                         QStringLiteral("Approved amount: Rs %1.").arg(money(totalsJson(approved).value("total").toDouble())));
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });

    m_http.route("/api/invoices/<arg>/reject", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.need("invoice.approve");
            const QJsonObject inv = lockInvoice(c, id);
            requireInvoiceStatus(inv, {"VERIFICATION_PENDING"});
            if (c.str("remarks").isEmpty())
                fail(400, QStringLiteral("Give the reason for rejecting the invoice."));
            const QJsonObject rev = currentRevision(c, inv);
            c.db.exec(QStringLiteral("UPDATE invoice_revisions SET status = 'REJECTED', decided_at = now(), decided_by = ? WHERE revision_id = ?"),
                      {c.user.id, rev.value("revisionId").toInteger()});
            approvalRecord(c, QStringLiteral("INVOICE_REVISION"), rev.value("revisionId").toInteger(), QStringLiteral("REJECT"), c.str("remarks"));
            setInvoiceStatus(c, inv, QStringLiteral("REJECTED"), {}, c.str("remarks"));
            slaEvent(c, id, QStringLiteral("CLOCK_STOP"), QStringLiteral("rejected"));
            notifyDealer(c, inv, QStringLiteral("INVOICE_REJECTED"), QStringLiteral("Invoice %1 rejected").arg(inv.value("invoiceNo").toString()), c.str("remarks"));
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });

    m_http.route("/api/invoices/<arg>/block", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.needAny({"invoice.verify", "invoice.approve"});
            const QJsonObject inv = lockInvoice(c, id);
            const bool unblock = c.body.value("unblock").toBool();
            requireInvoiceStatus(inv, {unblock ? "BLOCKED" : "VERIFICATION_PENDING"});
            if (c.str("remarks").isEmpty())
                fail(400, QStringLiteral("Give the reason."));
            setInvoiceStatus(c, inv, unblock ? QStringLiteral("VERIFICATION_PENDING") : QStringLiteral("BLOCKED"), {}, c.str("remarks"));
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });

    // ---- payments -----------------------------------------------------------------
    m_http.route("/api/invoices/<arg>/payment-processing", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.need("payment.record");
            const QJsonObject inv = lockInvoice(c, id);
            requireInvoiceStatus(inv, {"APPROVED"});
            setInvoiceStatus(c, inv, QStringLiteral("PAYMENT_PROCESSING"), QStringLiteral("payment_initiated_at = coalesce(payment_initiated_at, now())"), c.str("remarks"));
            return QJsonObject{{"invoice", invoiceDetail(c, id)}};
        });
    });

    // A payment is recorded against one ledger category, in part or in full, with its UTR and
    // the FARMS and PO references. Payments are never edited: a mistake is corrected with a
    // REVERSAL (negative amount) or an ADJUSTMENT.
    m_http.route("/api/invoices/<arg>/payments", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.need("payment.record");
            const QJsonObject inv = lockInvoice(c, id);
            requireInvoiceStatus(inv, {"APPROVED", "PAYMENT_PROCESSING", "PARTIALLY_PAID", "FULLY_PAID"});
            const QString category = c.str("category"), kind = c.str("kind").isEmpty() ? QStringLiteral("PAYMENT") : c.str("kind");
            const double amount = c.body.value("amount").toDouble();
            if (!kCategories.contains(category) || !oneOf(kind, {"PAYMENT", "ADJUSTMENT", "REVERSAL"}))
                fail(400, QStringLiteral("Give a ledger category and a kind: PAYMENT, ADJUSTMENT or REVERSAL."));
            if (c.str("paidOn").isEmpty() || c.db.scalar(QStringLiteral("SELECT ?::date > current_date"), {c.str("paidOn")}).toBool())
                fail(400, QStringLiteral("Enter the payment date (not in the future)."));
            const QJsonObject bal = c.db.row(QStringLiteral("SELECT approved, paid FROM invoice_category_balances WHERE invoice_id = ? AND category = ?::ledger_category"), {id, category});
            const double approved = bal.value("approved").toDouble(), paid = bal.value("paid").toDouble();
            if (kind == QLatin1String("PAYMENT")) {
                if (!(amount > 0))
                    fail(400, QStringLiteral("A payment amount must be more than zero."));
                if (c.str("utr").isEmpty())
                    fail(400, QStringLiteral("Enter the UTR of the bank transfer."));
                if (paid + amount > approved + 0.005)
                    fail(409, QStringLiteral("%1: only Rs %2 is still payable in this category.").arg(category, money(approved - paid)));
            } else {
                if (c.str("remarks").isEmpty() || amount == 0)
                    fail(400, QStringLiteral("A reversal or adjustment needs an amount and a reason."));
                if (kind == QLatin1String("REVERSAL") && (amount > 0 || paid + amount < -0.005))
                    fail(400, QStringLiteral("A reversal is a negative amount, at most what was paid in this category."));
                if (paid + amount > approved + 0.005 || paid + amount < -0.005)
                    fail(409, QStringLiteral("That would leave the category paid outside zero to the approved amount."));
            }
            const QJsonObject payment = c.db.row(QStringLiteral(
                "INSERT INTO payment_transactions (payment_no, invoice_id, dealer_id, category, kind, amount, paid_on, utr, bank_ref, farms_ref, po_no, remarks, recorded_by)"
                " VALUES (?, ?, ?, ?::ledger_category, ?, ?::numeric, ?::date, ?, ?, ?, ?, ?, ?) RETURNING *"),
                {c.db.nextDocNo(QStringLiteral("DHK-PAY")), id, inv.value("dealerId").toInteger(), category, kind, money(amount), c.str("paidOn"),
                 jsonBind(c.body.value("utr")), jsonBind(c.body.value("bankRef")), jsonBind(c.body.value("farmsRef")), jsonBind(c.body.value("poNo")),
                 jsonBind(c.body.value("remarks")), c.user.id});
            c.db.exec(QStringLiteral("UPDATE crash_invoices SET payment_initiated_at = coalesce(payment_initiated_at, now()) WHERE invoice_id = ?"), {id});
            c.audit(QStringLiteral("PAYMENT_") + kind, QStringLiteral("payment"), payment.value("paymentId").toInteger(), {}, payment, c.str("remarks"),
                    inv.value("crashId").toInteger(), id);
            settleInvoice(c, id);
            for (const char *role : {"DEALER_ADMIN", "DEALER_ACCOUNTS"})
                notifyRole(c.db, QLatin1String(role), inv.value("dealerId").toInteger(), QStringLiteral("PAYMENT"),
                           QStringLiteral("PAYMENT:%1:").arg(payment.value("paymentId").toInteger()), inv.value("crashId").toInteger(), id,
                           QStringLiteral("Payment on invoice %1").arg(inv.value("invoiceNo").toString()),
                           QStringLiteral("%1 %2: Rs %3.").arg(kind, category, money(amount)));
            c.status = 201;
            return QJsonObject{{"payment", payment}, {"invoice", invoiceDetail(c, id)}};
        });
    });

    m_http.route("/api/payments", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.needAny({"payment.record", "payment.view_own", "report.view"});
            const QVariant invoice = bindId(c.q("invoiceId").toLongLong()), dealer = bindId(c.q("dealerId").toLongLong());
            return QJsonObject{{"payments", c.db.rows(QStringLiteral(
                "SELECT p.*, i.invoice_no, d.legal_name AS dealer_name FROM payment_transactions p JOIN crash_invoices i USING (invoice_id)"
                " JOIN dealers d ON d.dealer_id = p.dealer_id WHERE (?::bigint IS NULL OR p.invoice_id = ?::bigint)"
                " AND (?::bigint IS NULL OR p.dealer_id = ?::bigint) ORDER BY p.payment_id DESC LIMIT 1000"), {invoice, invoice, dealer, dealer})}};
        });
    });
}
