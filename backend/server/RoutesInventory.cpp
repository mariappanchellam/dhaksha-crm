// Inventory: balances per warehouse (dealer-owned and consignment stock kept apart),
// the append-only stock ledger, parts requests from dealers and transfers from Chennai.
#include "ApiServer.h"

#include <QHttpServerRequest>

using Method = QHttpServerRequest::Method;

namespace {

double positiveQty(const QJsonValue &v)
{
    const double qty = v.toDouble();
    if (!(qty > 0))
        fail(400, QStringLiteral("Quantity must be more than zero."));
    return qty;
}

QString ownershipOf(const QJsonValue &v, const QString &fallback = {})
{
    const QString o = v.toString().isEmpty() ? fallback : v.toString();
    if (o != QLatin1String("DEALER_OWNED") && o != QLatin1String("CONSIGNMENT"))
        fail(400, QStringLiteral("Say whose stock this is: DEALER_OWNED or CONSIGNMENT."));
    return o;
}

const char kRequestSelect[] =
    "SELECT pr.*, d.legal_name AS dealer_name, cr.crash_no, u.full_name AS requested_by_name,"
    " (SELECT coalesce(json_agg(json_build_object('component_id', l.component_id, 'material_code', co.material_code,"
    "   'description', co.description, 'qty_requested', l.qty_requested, 'qty_dispatched', l.qty_dispatched,"
    "   'qty_received', l.qty_received) ORDER BY co.material_code), '[]')"
    "  FROM parts_request_lines l JOIN components co USING (component_id) WHERE l.parts_request_id = pr.parts_request_id) AS lines"
    // the parts invoices raised on the request (a dealer sees its own; row-level security)
    " , (SELECT coalesce(json_agg(json_build_object('parts_invoice_id', p.parts_invoice_id, 'invoice_no', p.invoice_no, 'total', p.total) ORDER BY p.parts_invoice_id), '[]')"
    "  FROM parts_invoices p WHERE p.parts_request_id = pr.parts_request_id AND p.status = 'ISSUED') AS parts_invoices"
    " FROM parts_requests pr JOIN dealers d USING (dealer_id) JOIN users u ON u.user_id = pr.requested_by"
    " LEFT JOIN crash_reports cr ON cr.crash_id = pr.crash_id ";
const char kTransferSelect[] =
    "SELECT t.*, fw.name AS from_warehouse, tw.name AS to_warehouse, tw.dealer_id AS to_dealer_id,"
    " (SELECT coalesce(json_agg(json_build_object('component_id', l.component_id, 'material_code', co.material_code,"
    "   'description', co.description, 'qty', l.qty, 'qty_received', l.qty_received) ORDER BY co.material_code), '[]')"
    "  FROM stock_transfer_lines l JOIN components co USING (component_id) WHERE l.transfer_id = t.transfer_id) AS lines"
    " FROM stock_transfers t JOIN warehouses fw ON fw.warehouse_id = t.from_warehouse_id"
    " JOIN warehouses tw ON tw.warehouse_id = t.to_warehouse_id ";

// parts_requests has no row-level security of its own, so the dealer filter is explicit here.
QJsonObject lockRequest(Ctx &c, qint64 id)
{
    const QJsonObject pr = c.db.row(QStringLiteral("SELECT * FROM parts_requests WHERE parts_request_id = ? FOR UPDATE"), {id});
    if (pr.isEmpty() || (!c.user.isChennai() && pr.value("dealerId").toInteger() != c.user.dealerId))
        fail(404, QStringLiteral("Parts request not found."));
    return pr;
}

void setRequestStatus(Ctx &c, const QJsonObject &pr, const QString &status, const QString &remarks = {})
{
    const qint64 id = pr.value("partsRequestId").toInteger();
    c.db.exec(QStringLiteral("UPDATE parts_requests SET status = ?::request_status WHERE parts_request_id = ?"), {status, id});
    c.audit(QStringLiteral("PARTS_REQUEST_STATUS"), QStringLiteral("parts_request"), id, {{"status", pr.value("status")}},
            {{"status", status}}, remarks, pr.value("crashId").toInteger());
}

} // namespace

QJsonObject ApiServer::warehouseFor(Ctx &c, qint64 warehouseId)
{
    const QJsonObject w = c.db.row(QStringLiteral("SELECT warehouse_id, owner, dealer_id, name, is_active FROM warehouses WHERE warehouse_id = ?"), {warehouseId});
    if (w.isEmpty() || (!c.user.isChennai() && w.value("dealerId").toInteger() != c.user.dealerId))
        fail(404, QStringLiteral("Warehouse not found."));
    if (!w.value("isActive").toBool())
        fail(409, QStringLiteral("That warehouse is not active."));
    return w;
}

void ApiServer::postStock(Ctx &c, const QString &type, qint64 warehouseId, qint64 componentId, const QString &ownership,
                          const QString &bucket, double qty, const QVariantMap &refs, const QString &remarks, const QString &clientRef)
{
    const QString q = QString::number(qty, 'f', 3);
    // Ledger row first: it can never be changed afterwards. Valued at the dealer price in force.
    c.db.exec(QStringLiteral(
        "INSERT INTO inventory_transactions (txn_type, warehouse_id, component_id, ownership, qty, bucket, unit_value, crash_id,"
        " invoice_id, parts_request_id, transfer_id, reservation_id, remarks, created_by, client_ref)"
        " VALUES (?::inv_txn_type, ?, ?, ?::stock_ownership, ?::numeric, ?,"
        "  (SELECT cp.dealer_price FROM component_prices cp JOIN price_lists p USING (price_list_id) WHERE cp.component_id = ?"
        "    AND p.status = 'APPROVED' AND p.effective_from <= current_date AND (p.effective_to IS NULL OR p.effective_to >= current_date)"
        "    ORDER BY p.effective_from DESC, p.price_list_id DESC LIMIT 1),"
        "  ?, ?, ?, ?, ?, ?, ?, ?::uuid)"),
        {type, warehouseId, componentId, ownership, q, bucket, componentId, refs.value("crash_id"), refs.value("invoice_id"),
         refs.value("parts_request_id"), refs.value("transfer_id"), refs.value("reservation_id"),
         remarks.isEmpty() ? QVariant() : QVariant(remarks), c.user.id, clientRef.isEmpty() ? QVariant() : QVariant(clientRef)});

    // Then the balance, in the same transaction. The CHECK constraints of inventory_balances
    // refuse negative stock and reserving more than is there; that surfaces as a 409.
    const QString zero = QStringLiteral("0");
    const QString physical = bucket == QLatin1String("PHYSICAL") ? q : zero;
    const QString reserved = bucket == QLatin1String("RESERVED") ? q : zero;
    const QString transit = bucket == QLatin1String("IN_TRANSIT") ? q : zero;
    const QString damaged = bucket == QLatin1String("DAMAGED") ? q : zero;
    const QString consumed = (type == QLatin1String("CONSUME") && bucket == QLatin1String("PHYSICAL")) ? QString::number(-qty, 'f', 3) : zero;
    const int updated = c.db.exec(QStringLiteral(
        "UPDATE inventory_balances SET physical_qty = physical_qty + ?::numeric, reserved_qty = reserved_qty + ?::numeric,"
        " in_transit_qty = in_transit_qty + ?::numeric, damaged_qty = damaged_qty + ?::numeric, consumed_qty = consumed_qty + ?::numeric,"
        " version = version + 1, updated_at = now() WHERE warehouse_id = ? AND component_id = ? AND ownership = ?::stock_ownership"),
        {physical, reserved, transit, damaged, consumed, warehouseId, componentId, ownership}).numRowsAffected();
    if (updated == 0)
        c.db.exec(QStringLiteral("INSERT INTO inventory_balances (warehouse_id, component_id, ownership, physical_qty, reserved_qty,"
                                 " in_transit_qty, damaged_qty, consumed_qty) VALUES (?, ?, ?::stock_ownership, ?::numeric, ?::numeric,"
                                 " ?::numeric, ?::numeric, ?::numeric)"),
                  {warehouseId, componentId, ownership, physical, reserved, transit, damaged, consumed});
}

void ApiServer::registerInventoryRoutes()
{
    m_http.route("/api/inventory/balances", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.needAny({"inventory.view_all", "inventory.view_own"});
            const bool all = c.user.isChennai() && c.can("inventory.view_all");
            const QVariant wh = bindId(c.q("warehouseId").toLongLong()), comp = bindId(c.q("componentId").toLongLong());
            return QJsonObject{{"balances", c.db.rows(QStringLiteral(
                "SELECT b.*, w.name AS warehouse_name, w.owner AS warehouse_owner, w.dealer_id, co.material_code, co.description, co.uom,"
                " co.reorder_level, co.min_stock_qty, (b.available_qty <= co.reorder_level AND co.reorder_level > 0) AS low_stock"
                " FROM inventory_balances b JOIN warehouses w USING (warehouse_id) JOIN components co USING (component_id)"
                " WHERE (?::boolean OR w.dealer_id = ?::bigint) AND (?::bigint IS NULL OR b.warehouse_id = ?::bigint)"
                " AND (?::bigint IS NULL OR b.component_id = ?::bigint) AND (NOT ?::boolean OR (b.available_qty <= co.reorder_level AND co.reorder_level > 0))"
                " ORDER BY w.name, co.material_code, b.ownership"),
                {all, bindId(c.user.dealerId), wh, wh, comp, comp, c.q("low") == QLatin1String("1")})}};
        });
    });

    m_http.route("/api/inventory/transactions", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.needAny({"inventory.view_all", "inventory.view_own"});
            const bool all = c.user.isChennai() && c.can("inventory.view_all");
            const QVariant wh = bindId(c.q("warehouseId").toLongLong()), comp = bindId(c.q("componentId").toLongLong());
            const QVariant crash = bindId(c.q("crashId").toLongLong());
            return QJsonObject{{"transactions", c.db.rows(QStringLiteral(
                "SELECT t.*, w.name AS warehouse_name, co.material_code, co.description, u.full_name AS created_by_name"
                " FROM inventory_transactions t JOIN warehouses w USING (warehouse_id) JOIN components co USING (component_id)"
                " JOIN users u ON u.user_id = t.created_by"
                " WHERE (?::boolean OR w.dealer_id = ?::bigint) AND (?::bigint IS NULL OR t.warehouse_id = ?::bigint)"
                " AND (?::bigint IS NULL OR t.component_id = ?::bigint) AND (?::bigint IS NULL OR t.crash_id = ?::bigint)"
                " ORDER BY t.txn_id DESC LIMIT 1000"),
                {all, bindId(c.user.dealerId), wh, wh, comp, comp, crash, crash})}};
        });
    });

    // Stock movements entered by hand: opening stock, receipts, issues, returns, damage, corrections.
    // A mistake is corrected by another entry, never by editing.
    m_http.route("/api/inventory/transactions", Method::Post, [this](const QHttpServerRequest &r) {
        return api(r, [this](Ctx &c) {
            c.need("inventory.adjust");
            const QString ref = c.str("clientRef");
            if (!ref.isEmpty() && c.db.scalar(QStringLiteral("SELECT 1 FROM inventory_transactions WHERE client_ref = ?::uuid"), {ref}).isValid())
                return QJsonObject{{"ok", true}, {"alreadyPosted", true}};
            const QString type = c.str("type"), remarks = c.str("remarks");
            const qint64 wh = c.num("warehouseId"), comp = c.num("componentId");
            const QJsonObject w = warehouseFor(c, wh);
            // Chennai's own stock is consignment (Dhaksha-owned); a dealer warehouse holds both kinds.
            const QString ownership = ownershipOf(c.body.value("ownership"),
                w.value("owner").toString() == QLatin1String("CHENNAI") ? QStringLiteral("CONSIGNMENT") : QString());
            const double qty = c.body.value("qty").toDouble();
            if (type == QLatin1String("OPENING") || type == QLatin1String("INWARD") || type == QLatin1String("RETURN")) {
                postStock(c, type, wh, comp, ownership, QStringLiteral("PHYSICAL"), positiveQty(c.body.value("qty")), {}, remarks, ref);
            } else if (type == QLatin1String("OUTWARD")) {
                postStock(c, type, wh, comp, ownership, QStringLiteral("PHYSICAL"), -positiveQty(c.body.value("qty")), {}, remarks, ref);
            } else if (type == QLatin1String("DAMAGE")) {
                postStock(c, type, wh, comp, ownership, QStringLiteral("PHYSICAL"), -positiveQty(c.body.value("qty")), {}, remarks, ref);
                postStock(c, type, wh, comp, ownership, QStringLiteral("DAMAGED"), qty, {}, remarks);
            } else if (type == QLatin1String("ADJUSTMENT")) {
                if (qty == 0 || remarks.isEmpty())
                    fail(400, QStringLiteral("An adjustment needs a quantity (plus or minus) and a reason."));
                postStock(c, type, wh, comp, ownership, QStringLiteral("PHYSICAL"), qty, {}, remarks, ref);
            } else {
                fail(400, QStringLiteral("Type must be OPENING, INWARD, OUTWARD, RETURN, DAMAGE or ADJUSTMENT."));
            }
            c.audit(QStringLiteral("STOCK_") + type, QStringLiteral("inventory"), QStringLiteral("%1/%2").arg(wh).arg(comp), {}, c.body, remarks);
            c.status = 201;
            return QJsonObject{{"balance", c.db.row(QStringLiteral(
                "SELECT * FROM inventory_balances WHERE warehouse_id = ? AND component_id = ? AND ownership = ?::stock_ownership"), {wh, comp, ownership})}};
        });
    });

    // --- parts requests: a dealer asks Chennai for parts -------------------------
    m_http.route("/api/parts-requests", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.needAny({"inventory.request", "inventory.dispatch", "inventory.view_all"});
            const QVariant status = jsonBind(c.q("status"));
            return QJsonObject{{"partsRequests", c.db.rows(QLatin1String(kRequestSelect) + QStringLiteral(
                "WHERE (?::boolean OR pr.dealer_id = ?::bigint) AND (?::text IS NULL OR pr.status = ?::request_status)"
                " ORDER BY pr.parts_request_id DESC LIMIT 500"), {c.user.isChennai(), bindId(c.user.dealerId), status, status})}};
        });
    });
    m_http.route("/api/parts-requests/<arg>", Method::Get, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.needAny({"inventory.request", "inventory.dispatch", "inventory.view_all"});
            QJsonObject pr = found(c.db.row(QLatin1String(kRequestSelect) + QStringLiteral(
                "WHERE pr.parts_request_id = ? AND (?::boolean OR pr.dealer_id = ?::bigint)"), {id, c.user.isChennai(), bindId(c.user.dealerId)}),
                QStringLiteral("Parts request"));
            pr.insert("transfers", c.db.rows(QLatin1String(kTransferSelect) + QStringLiteral("WHERE t.parts_request_id = ? ORDER BY t.transfer_id"), {id}));
            return QJsonObject{{"partsRequest", pr}};
        });
    });
    m_http.route("/api/parts-requests", Method::Post, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.need("inventory.request");
            if (!c.user.isDealer())
                fail(403, QStringLiteral("Parts requests are raised from a dealer login."));
            const qint64 crashId = c.num("crashId");
            // The crash must be one this dealer can see (row-level security).
            if (crashId && !c.db.scalar(QStringLiteral("SELECT 1 FROM crash_reports WHERE crash_id = ?"), {crashId}).isValid())
                fail(404, QStringLiteral("Crash not found."));
            const QJsonArray lines = c.body.value("lines").toArray();
            if (lines.isEmpty())
                fail(400, QStringLiteral("Add at least one part."));
            const bool submit = c.body.value("submit").toBool();
            const QJsonObject invoice = crashId ? c.db.row(QStringLiteral("SELECT invoice_id FROM crash_invoices WHERE crash_id = ?"), {crashId}) : QJsonObject();
            const qint64 id = c.db.scalar(QStringLiteral(
                "INSERT INTO parts_requests (request_no, dealer_id, crash_id, invoice_id, status, requested_by)"
                " VALUES (?, ?, ?, ?, ?::request_status, ?) RETURNING parts_request_id"),
                {c.db.nextDocNo(QStringLiteral("DHK-PR")), c.user.dealerId, bindId(crashId), bindId(invoice.value("invoiceId").toInteger()),
                 submit ? QStringLiteral("SUBMITTED") : QStringLiteral("DRAFT"), c.user.id}).toLongLong();
            for (const QJsonValue &v : lines)
                c.db.exec(QStringLiteral("INSERT INTO parts_request_lines (parts_request_id, component_id, qty_requested) VALUES (?, ?, ?::numeric)"),
                          {id, v.toObject().value("componentId").toInteger(), QString::number(positiveQty(v.toObject().value("qty")), 'f', 3)});
            c.audit(QStringLiteral("PARTS_REQUEST_CREATE"), QStringLiteral("parts_request"), id, {}, c.body, {}, crashId);
            if (submit)
                notifyRole(c.db, QStringLiteral("CHN_INVENTORY_MANAGER"), 0, QStringLiteral("PARTS_REQUEST"), QStringLiteral("PARTS_REQUEST:%1:").arg(id),
                           crashId, 0, QStringLiteral("New parts request"), QStringLiteral("A dealer has requested parts."));
            c.status = 201;
            return QJsonObject{{"partsRequest", c.db.row(QLatin1String(kRequestSelect) + QStringLiteral("WHERE pr.parts_request_id = ?"), {id})}};
        });
    });
    m_http.route("/api/parts-requests/<arg>/submit", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.need("inventory.request");
            const QJsonObject pr = lockRequest(c, id);
            if (pr.value("status").toString() != QLatin1String("DRAFT"))
                fail(409, QStringLiteral("Only a draft request can be submitted."));
            setRequestStatus(c, pr, QStringLiteral("SUBMITTED"));
            notifyRole(c.db, QStringLiteral("CHN_INVENTORY_MANAGER"), 0, QStringLiteral("PARTS_REQUEST"), QStringLiteral("PARTS_REQUEST:%1:").arg(id),
                       pr.value("crashId").toInteger(), 0, QStringLiteral("New parts request"), QStringLiteral("A dealer has requested parts."));
            return QJsonObject{{"partsRequest", c.db.row(QLatin1String(kRequestSelect) + QStringLiteral("WHERE pr.parts_request_id = ?"), {id})}};
        });
    });
    m_http.route("/api/parts-requests/<arg>/cancel", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.need("inventory.request");
            const QJsonObject pr = lockRequest(c, id);
            const QString status = pr.value("status").toString();
            if (status != QLatin1String("DRAFT") && status != QLatin1String("SUBMITTED") && status != QLatin1String("APPROVED"))
                fail(409, QStringLiteral("This request has already been dispatched and cannot be cancelled."));
            setRequestStatus(c, pr, QStringLiteral("CANCELLED"), c.str("remarks"));
            return QJsonObject{{"partsRequest", c.db.row(QLatin1String(kRequestSelect) + QStringLiteral("WHERE pr.parts_request_id = ?"), {id})}};
        });
    });
    m_http.route("/api/parts-requests/<arg>/decision", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.need("inventory.dispatch");
            const QJsonObject pr = lockRequest(c, id);
            if (pr.value("status").toString() != QLatin1String("SUBMITTED"))
                fail(409, QStringLiteral("Only a submitted request can be approved or rejected."));
            const bool approve = c.body.value("approve").toBool();
            if (!approve && c.str("remarks").isEmpty())
                fail(400, QStringLiteral("Give the reason for rejecting the request."));
            c.db.exec(QStringLiteral("INSERT INTO approval_records (entity_type, entity_id, action, actor_id, remarks, key_id)"
                                     " VALUES ('PARTS_REQUEST', ?, ?, ?, ?, ?)"),
                      {id, approve ? QStringLiteral("APPROVE") : QStringLiteral("REJECT"), c.user.id, jsonBind(c.body.value("remarks")), bindId(c.user.keyId)});
            setRequestStatus(c, pr, approve ? QStringLiteral("APPROVED") : QStringLiteral("REJECTED"), c.str("remarks"));
            notifyRole(c.db, QStringLiteral("DEALER_ADMIN"), pr.value("dealerId").toInteger(), QStringLiteral("PARTS_REQUEST_DECISION"),
                       QStringLiteral("PARTS_REQUEST_DECISION:%1:").arg(id), pr.value("crashId").toInteger(), 0,
                       QStringLiteral("Parts request %1 %2").arg(pr.value("requestNo").toString(), approve ? QStringLiteral("approved") : QStringLiteral("rejected")),
                       c.str("remarks").isEmpty() ? QStringLiteral("Chennai will dispatch the parts.") : c.str("remarks"));
            return QJsonObject{{"partsRequest", c.db.row(QLatin1String(kRequestSelect) + QStringLiteral("WHERE pr.parts_request_id = ?"), {id})}};
        });
    });

    // --- transfers: Chennai dispatches, the receiving warehouse confirms ---------
    m_http.route("/api/transfers", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.needAny({"inventory.request", "inventory.dispatch", "inventory.view_all", "inventory.view_own"});
            const QVariant status = jsonBind(c.q("status"));
            return QJsonObject{{"transfers", c.db.rows(QLatin1String(kTransferSelect) + QStringLiteral(
                "WHERE (?::boolean OR tw.dealer_id = ?::bigint) AND (?::text IS NULL OR t.status = ?::text) ORDER BY t.transfer_id DESC LIMIT 500"),
                {c.user.isChennai(), bindId(c.user.dealerId), status, status})}};
        });
    });

    // Dispatch from a Chennai warehouse. Stock leaves the source at once and shows as
    // "in transit" at the destination until it is received. With partsRequestId the
    // quantities are checked against, and recorded on, that request.
    m_http.route("/api/transfers", Method::Post, [this](const QHttpServerRequest &r) {
        return api(r, [this](Ctx &c) {
            c.need("inventory.dispatch");
            const qint64 from = c.num("fromWarehouseId"), to = c.num("toWarehouseId"), requestId = c.num("partsRequestId");
            const QJsonObject fromW = warehouseFor(c, from), toW = warehouseFor(c, to);
            const QString fromOwnership = ownershipOf(c.body.value("fromOwnership"), QStringLiteral("CONSIGNMENT"));
            // Billed to the dealer (SAP document) = dealer-owned; otherwise it stays Dhaksha's consignment stock.
            const QString toOwnership = ownershipOf(c.body.value("toOwnership"));
            const QJsonArray lines = c.body.value("lines").toArray();
            if (lines.isEmpty())
                fail(400, QStringLiteral("Add at least one part."));
            QJsonObject pr;
            if (requestId) {
                pr = lockRequest(c, requestId);
                const QString status = pr.value("status").toString();
                if (status != QLatin1String("APPROVED") && status != QLatin1String("PARTIALLY_DISPATCHED"))
                    fail(409, QStringLiteral("Approve the parts request before dispatching."));
                if (toW.value("dealerId").toInteger() != pr.value("dealerId").toInteger())
                    fail(400, QStringLiteral("The destination warehouse does not belong to the dealer who asked."));
            }
            const qint64 crashId = pr.value("crashId").toInteger();
            const qint64 id = c.db.scalar(QStringLiteral(
                "INSERT INTO stock_transfers (transfer_no, from_warehouse_id, to_warehouse_id, parts_request_id, sap_document_no, courier,"
                " tracking_no, status, dispatched_at) VALUES (?,?,?,?,?,?,?,'DISPATCHED', now()) RETURNING transfer_id"),
                {c.db.nextDocNo(QStringLiteral("DHK-ST")), from, to, bindId(requestId), jsonBind(c.body.value("sapDocumentNo")),
                 jsonBind(c.body.value("courier")), jsonBind(c.body.value("trackingNo"))}).toLongLong();
            const QVariantMap refs{{"transfer_id", id}, {"parts_request_id", bindId(requestId)}, {"crash_id", bindId(crashId)}};
            for (const QJsonValue &v : lines) {
                const qint64 comp = v.toObject().value("componentId").toInteger();
                const double qty = positiveQty(v.toObject().value("qty"));
                if (requestId) {
                    const int n = c.db.exec(QStringLiteral(
                        "UPDATE parts_request_lines SET qty_dispatched = qty_dispatched + ?::numeric WHERE parts_request_id = ? AND component_id = ?"
                        " AND qty_dispatched + ?::numeric <= qty_requested"), {QString::number(qty, 'f', 3), requestId, comp, QString::number(qty, 'f', 3)}).numRowsAffected();
                    if (n != 1)
                        fail(409, QStringLiteral("A part is not on the request, or more is being sent than was asked for."));
                }
                c.db.exec(QStringLiteral("INSERT INTO stock_transfer_lines (transfer_id, component_id, qty) VALUES (?, ?, ?::numeric)"),
                          {id, comp, QString::number(qty, 'f', 3)});
                postStock(c, QStringLiteral("TRANSFER_OUT"), from, comp, fromOwnership, QStringLiteral("PHYSICAL"), -qty, refs);
                postStock(c, QStringLiteral("TRANSFER_IN"), to, comp, toOwnership, QStringLiteral("IN_TRANSIT"), qty, refs);
            }
            if (requestId) {
                const bool complete = !c.db.scalar(QStringLiteral(
                    "SELECT 1 FROM parts_request_lines WHERE parts_request_id = ? AND qty_dispatched < qty_requested LIMIT 1"), {requestId}).isValid();
                setRequestStatus(c, pr, complete ? QStringLiteral("DISPATCHED") : QStringLiteral("PARTIALLY_DISPATCHED"));
            }
            c.audit(QStringLiteral("TRANSFER_DISPATCH"), QStringLiteral("stock_transfer"), id, {}, c.body, {}, crashId);
            if (toW.value("dealerId").toInteger())
                notifyRole(c.db, QStringLiteral("DEALER_ADMIN"), toW.value("dealerId").toInteger(), QStringLiteral("PARTS_DISPATCHED"),
                           QStringLiteral("PARTS_DISPATCHED:%1:").arg(id), crashId, 0, QStringLiteral("Parts dispatched"),
                           QStringLiteral("Chennai has dispatched parts to you. Confirm when they arrive."));
            c.status = 201;
            return QJsonObject{{"transfer", c.db.row(QLatin1String(kTransferSelect) + QStringLiteral("WHERE t.transfer_id = ?"), {id})}};
        });
    });

    // The destination confirms what arrived. Anything short is written off the in-transit
    // figure with a remark, so it stays visible in the ledger.
    m_http.route("/api/transfers/<arg>/receive", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.needAny({"inventory.request", "inventory.dispatch"});
            const QJsonObject t = found(c.db.row(QStringLiteral("SELECT * FROM stock_transfers WHERE transfer_id = ? FOR UPDATE"), {id}), QStringLiteral("Transfer"));
            const qint64 to = t.value("toWarehouseId").toInteger(), requestId = t.value("partsRequestId").toInteger();
            warehouseFor(c, to); // a dealer can only receive into its own warehouse
            if (t.value("status").toString() != QLatin1String("DISPATCHED"))
                fail(409, QStringLiteral("This transfer is not waiting to be received."));
            QHash<qint64, double> received;
            for (const QJsonValue &v : c.body.value("lines").toArray())
                received.insert(v.toObject().value("componentId").toInteger(), v.toObject().value("qtyReceived").toDouble());
            const qint64 crashId = requestId ? c.db.scalar(QStringLiteral("SELECT crash_id FROM parts_requests WHERE parts_request_id = ?"), {requestId}).toLongLong() : 0;
            const QVariantMap refs{{"transfer_id", id}, {"parts_request_id", bindId(requestId)}, {"crash_id", bindId(crashId)}};
            QSqlQuery q = c.db.exec(QStringLiteral(
                "SELECT l.component_id, l.qty, (SELECT x.ownership::text FROM inventory_transactions x WHERE x.transfer_id = l.transfer_id"
                " AND x.component_id = l.component_id AND x.bucket = 'IN_TRANSIT' AND x.qty > 0 LIMIT 1) FROM stock_transfer_lines l WHERE l.transfer_id = ?"), {id});
            struct Line { qint64 comp; double qty; QString ownership; };
            QList<Line> lines;
            while (q.next())
                lines.append({q.value(0).toLongLong(), q.value(1).toDouble(), q.value(2).toString()});
            for (const Line &l : lines) {
                const double got = received.contains(l.comp) ? received.value(l.comp) : l.qty;
                if (got < 0 || got > l.qty)
                    fail(400, QStringLiteral("Received quantity must be between zero and the quantity sent."));
                postStock(c, QStringLiteral("TRANSFER_IN"), to, l.comp, l.ownership, QStringLiteral("IN_TRANSIT"), -l.qty, refs,
                          got < l.qty ? QStringLiteral("Short received: %1 of %2").arg(got).arg(l.qty) : QString());
                if (got > 0)
                    postStock(c, QStringLiteral("TRANSFER_IN"), to, l.comp, l.ownership, QStringLiteral("PHYSICAL"), got, refs);
                c.db.exec(QStringLiteral("UPDATE stock_transfer_lines SET qty_received = ?::numeric WHERE transfer_id = ? AND component_id = ?"),
                          {QString::number(got, 'f', 3), id, l.comp});
                if (requestId)
                    c.db.exec(QStringLiteral("UPDATE parts_request_lines SET qty_received = qty_received + ?::numeric WHERE parts_request_id = ? AND component_id = ?"),
                              {QString::number(got, 'f', 3), requestId, l.comp});
            }
            c.db.exec(QStringLiteral("UPDATE stock_transfers SET status = 'RECEIVED', received_at = now() WHERE transfer_id = ?"), {id});
            if (requestId) {
                const QJsonObject pr = c.db.row(QStringLiteral("SELECT * FROM parts_requests WHERE parts_request_id = ? FOR UPDATE"), {requestId});
                const bool open = c.db.scalar(QStringLiteral("SELECT 1 FROM stock_transfers WHERE parts_request_id = ? AND status = 'DISPATCHED' LIMIT 1"), {requestId}).isValid();
                if (pr.value("status").toString() == QLatin1String("DISPATCHED") && !open)
                    setRequestStatus(c, pr, QStringLiteral("RECEIVED"));
            }
            c.audit(QStringLiteral("TRANSFER_RECEIVE"), QStringLiteral("stock_transfer"), id, {}, c.body, {}, crashId);
            return QJsonObject{{"transfer", c.db.row(QLatin1String(kTransferSelect) + QStringLiteral("WHERE t.transfer_id = ?"), {id})}};
        });
    });
}
