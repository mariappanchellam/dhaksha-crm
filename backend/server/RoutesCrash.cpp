// Crash management: report, duplicate check, dealer assignment, field inspection,
// repair approval and the status trail (docs/crash_states.mmd).
#include "ApiServer.h"

#include <QHttpServerRequest>

using Method = QHttpServerRequest::Method;

namespace {

// Same drone, crash times this close together: shown to Chennai as a possible duplicate.
constexpr int kDuplicateWindowHours = 24;

// Status changes made through POST /api/crashes/{id}/status and the permission each needs.
// The other arrows of the state diagram have their own endpoints (assign, inspection,
// repair-decision, duplicate) because they carry data.
struct Transition {
    const char *from;
    const char *to;
    const char *permission;
    const char *altPermission;
};
const Transition kTransitions[] = {
    {"REPORTED", "ACKNOWLEDGED", "crash.assign", nullptr},
    {"REPAIR_APPROVED", "PARTS_REQUESTED", "crash.update_repair", nullptr},
    {"REPAIR_APPROVED", "REPAIR_IN_PROGRESS", "crash.update_repair", nullptr},
    {"PARTS_REQUESTED", "PARTS_AVAILABLE", "crash.update_repair", "inventory.dispatch"},
    {"PARTS_AVAILABLE", "REPAIR_IN_PROGRESS", "crash.update_repair", nullptr},
    {"REPAIR_IN_PROGRESS", "REPAIR_COMPLETED", "crash.update_repair", nullptr},
    {"REPAIR_COMPLETED", "CUSTOMER_HANDOVER", "crash.update_repair", nullptr},
    {"CUSTOMER_HANDOVER", "QC_PENDING", "crash.update_repair", nullptr},
    {"QC_PENDING", "CLOSED", "crash.qc", nullptr},
    {"QC_PENDING", "REPAIR_IN_PROGRESS", "crash.qc", nullptr}, // QC failed
    {"DEALER_ASSIGNED", "BLOCKED", "crash.update_repair", "crash.assign"},
    {"REPAIR_IN_PROGRESS", "BLOCKED", "crash.update_repair", "crash.assign"},
    {"BLOCKED", "DEALER_ASSIGNED", "crash.assign", nullptr},
};

const QList<Col> kReportCols{{"pilotId", "pilot_id", "bigint"}, {"pilotName", "pilot_name", "text"},
    {"pilotMobile", "pilot_mobile", "text"}, {"crashAt", "crash_at", "timestamptz"}, {"latitude", "latitude", "numeric"},
    {"longitude", "longitude", "numeric"}, {"address", "address", "text"}, {"locality", "locality", "text"},
    {"district", "district", "text"}, {"state", "state", "text"}, {"postalCode", "postal_code", "text"},
    {"description", "description", "text"}, {"ticketType", "ticket_type", "text"}, {"priority", "priority", "text"},
    {"clientRef", "client_ref", "uuid"}};
// Classification fields Chennai (or the inspecting dealer) may set.
const QList<Col> kClassifyCols{{"warrantyBasis", "warranty_basis", "warranty_basis"}, {"repairCategory", "repair_category", "text"},
    {"causeCategory", "cause_category", "text"}};
const QList<Col> kChennaiEditCols{{"ticketType", "ticket_type", "text"}, {"priority", "priority", "text"},
    {"warrantyBasis", "warranty_basis", "warranty_basis"}, {"repairCategory", "repair_category", "text"},
    {"causeCategory", "cause_category", "text"}, {"qcCategory", "qc_category", "text"}, {"qcRemarks", "qc_remarks", "text"},
    {"resolution", "resolution", "text"}, {"pilotName", "pilot_name", "text"}, {"pilotMobile", "pilot_mobile", "text"},
    {"description", "description", "text"}, {"legacyTicketNo", "legacy_ticket_no", "text"}};

// The crash row, locked for this transaction. Row-level security hides other dealers' and
// other customers' crashes, so they answer "not found".
QJsonObject lockCrash(Ctx &c, qint64 id)
{
    const QJsonObject crash = found(c.db.row(QStringLiteral("SELECT * FROM crash_reports WHERE crash_id = ? FOR UPDATE"), {id}),
                                    QStringLiteral("Crash"));
    // Optional optimistic lock: two people editing one crash do not overwrite each other.
    if (c.body.contains("rowVersion") && c.body.value("rowVersion").toInt() != crash.value("rowVersion").toInt())
        fail(409, QStringLiteral("Someone else changed this crash. Reload it and try again."));
    return crash;
}

void requireStatus(const QJsonObject &crash, std::initializer_list<const char *> allowed)
{
    const QString status = crash.value("status").toString();
    for (const char *a : allowed)
        if (status == QLatin1String(a))
            return;
    fail(409, QStringLiteral("Not possible while the crash is %1.").arg(status));
}

} // namespace

// In-app notification to every active user holding a role (optionally of one dealer only).
void notifyRole(Db &db, const QString &role, qint64 dealerId, const QString &eventType, const QString &dedupePrefix,
                qint64 crashId, qint64 invoiceId, const QString &title, const QString &body)
{
    db.exec(QStringLiteral(
        "WITH n AS (INSERT INTO notifications (event_type, dedupe_key, recipient_id, dealer_id, crash_id, invoice_id, title, body)"
        " SELECT ?::text, ?::text || u.user_id::text, u.user_id, ?::bigint, ?::bigint, ?::bigint, ?::text, ?::text"
        " FROM users u JOIN user_roles r USING (user_id) WHERE r.role_code = ?::text AND u.status = 'ACTIVE'"
        " AND (?::bigint IS NULL OR u.dealer_id = ?::bigint) ON CONFLICT (dedupe_key) DO NOTHING RETURNING notification_id)"
        " INSERT INTO notification_deliveries (notification_id, channel, status) SELECT notification_id, 'IN_APP', 'DELIVERED' FROM n"),
        {eventType, dedupePrefix, bindId(dealerId), bindId(crashId), bindId(invoiceId), title, body, role, bindId(dealerId), bindId(dealerId)});
}

void ApiServer::changeCrashStatus(Ctx &c, const QJsonObject &crash, const QString &to, const QString &remarks)
{
    const qint64 id = crash.value("crashId").toInteger();
    const QString from = crash.value("status").toString();
    c.db.exec(QStringLiteral(
        "UPDATE crash_reports SET status = ?::crash_status, row_version = row_version + 1, updated_at = now(),"
        " field_closed_at = CASE WHEN ?::text = 'CUSTOMER_HANDOVER' THEN now() ELSE field_closed_at END,"
        " closed_at = CASE WHEN ?::text = 'CLOSED' THEN now() ELSE closed_at END WHERE crash_id = ?"),
        {to, to, to, id});
    c.db.exec(QStringLiteral("INSERT INTO crash_status_history (crash_id, from_status, to_status, changed_by, remarks)"
                             " VALUES (?, ?::crash_status, ?::crash_status, ?, ?)"),
              {id, from, to, c.user.id, remarks.isEmpty() ? QVariant() : QVariant(remarks)});
    c.audit(QStringLiteral("CRASH_STATUS"), QStringLiteral("crash"), id, {{"status", from}}, {{"status", to}}, remarks, id);
}

QJsonObject ApiServer::crashDetail(Ctx &c, qint64 crashId)
{
    QJsonObject crash = found(c.db.row(QStringLiteral(
        "SELECT cr.*, d.serial_no, d.uin, d.model_code, d.warranty_expiry, d.amc_expiry, cu.name AS customer_name,"
        " cu.mobile AS customer_mobile, dl.legal_name AS dealer_name, dl.contact_person AS dealer_contact, dl.mobile AS dealer_mobile,"
        " e.name AS engineer_name FROM crash_reports cr JOIN drones d ON d.drone_id = cr.drone_id"
        " JOIN customers cu ON cu.customer_id = cr.customer_id LEFT JOIN dealers dl ON dl.dealer_id = cr.assigned_dealer_id"
        " LEFT JOIN engineers e ON e.engineer_id = cr.assigned_engineer_id WHERE cr.crash_id = ?"), {crashId}), QStringLiteral("Crash"));
    crash.insert("history", c.db.rows(QStringLiteral(
        "SELECT h.id, h.from_status, h.to_status, h.changed_at, h.remarks, u.full_name AS changed_by_name"
        " FROM crash_status_history h JOIN users u ON u.user_id = h.changed_by WHERE h.crash_id = ? ORDER BY h.id"), {crashId}));
    crash.insert("assignments", c.db.rows(QStringLiteral(
        "SELECT a.*, dl.legal_name AS dealer_name, e.name AS engineer_name FROM dealer_assignments a JOIN dealers dl USING (dealer_id)"
        " LEFT JOIN engineers e USING (engineer_id) WHERE a.crash_id = ? ORDER BY a.assignment_id"), {crashId}));
    if (!c.user.isCustomer())
        crash.insert("inspections", c.db.rows(QStringLiteral(
            "SELECT i.*, (SELECT coalesce(json_agg(json_build_object('component_id', f.component_id, 'material_code', co.material_code,"
            " 'description', co.description, 'action', f.action, 'qty', f.qty, 'note', f.note) ORDER BY co.material_code), '[]')"
            " FROM inspection_findings f JOIN components co USING (component_id) WHERE f.inspection_id = i.inspection_id) AS items"
            " FROM field_inspections i WHERE i.crash_id = ? ORDER BY i.inspection_id"), {crashId}));
    // Customers cannot read invoices at all (row-level security), so this is empty for them.
    const QJsonObject invoice = c.db.row(QStringLiteral("SELECT invoice_id, invoice_no, status, bill_to FROM crash_invoices WHERE crash_id = ?"), {crashId});
    crash.insert("invoice", invoice.isEmpty() ? QJsonValue() : QJsonValue(invoice));
    if (c.user.isChennai())
        crash.insert("possibleDuplicates", c.db.rows(QStringLiteral(
            "SELECT o.crash_id, o.crash_no, o.crash_at, o.status FROM crash_reports o JOIN crash_reports me ON me.crash_id = ?"
            " WHERE o.drone_id = me.drone_id AND o.crash_id <> me.crash_id AND o.status NOT IN ('DUPLICATE', 'REJECTED')"
            " AND o.crash_at BETWEEN me.crash_at - make_interval(hours => ?::int) AND me.crash_at + make_interval(hours => ?::int)"
            " ORDER BY o.crash_id"), {crashId, kDuplicateWindowHours, kDuplicateWindowHours}));
    return crash;
}

void ApiServer::registerCrashRoutes()
{
    // Report a crash: customer (own drones), Chennai, or a dealer whose role has crash.report.
    m_http.route("/api/crashes", Method::Post, [this](const QHttpServerRequest &r) {
        return api(r, [this](Ctx &c) {
            c.need("crash.report");
            // A retried offline sync carries the same clientRef and must not create a second crash.
            if (!c.str("clientRef").isEmpty()) {
                const QVariant existing = c.db.scalar(QStringLiteral("SELECT crash_id FROM crash_reports WHERE client_ref = ?::uuid"), {c.str("clientRef")});
                if (existing.isValid())
                    return QJsonObject{{"crash", crashDetail(c, existing.toLongLong())}, {"alreadyReported", true}};
            }
            const QJsonObject drone = c.db.row(QStringLiteral(
                "SELECT drone_id, customer_id FROM drones WHERE drone_id = ?::bigint OR upper(serial_no) = upper(?::text) OR upper(uin) = upper(?::text)"),
                {bindId(c.num("droneId")), jsonBind(c.body.value("serialNo")), jsonBind(c.body.value("uin"))});
            if (drone.isEmpty() || (c.user.isCustomer() && drone.value("customerId").toInteger() != c.user.customerId))
                fail(404, QStringLiteral("Drone not found. Check the UIN or serial number."));
            qint64 customerId = drone.value("customerId").toInteger();
            if (!customerId && c.user.isChennai())
                customerId = c.num("customerId");
            if (!customerId)
                fail(400, QStringLiteral("This drone has no customer on record. Ask Chennai to complete the drone record."));
            if (c.str("crashAt").isEmpty())
                fail(400, QStringLiteral("Enter the date and time of the crash."));
            if (c.db.scalar(QStringLiteral("SELECT ?::timestamptz > now() + interval '10 minutes'"), {c.str("crashAt")}).toBool())
                fail(400, QStringLiteral("The crash time cannot be in the future."));

            QString source = c.user.isCustomer() ? QStringLiteral("CUSTOMER_APP") : c.user.isDealer() ? QStringLiteral("DEALER") : QStringLiteral("CHENNAI");
            if (c.user.isChennai() && c.str("source") == QLatin1String("WHATSAPP_IMPORT"))
                source = QStringLiteral("WHATSAPP_IMPORT");
            QList<QPair<QString, QVariant>> fixed{{"crash_no", c.db.nextDocNo(QStringLiteral("DHK-CR"))},
                {"drone_id", drone.value("droneId").toInteger()}, {"customer_id", customerId},
                {"source::crash_source", source}, {"reported_by", c.user.id}};
            if (c.user.isDealer()) // a dealer's own report stays visible to that dealer; Chennai still assigns formally
                fixed.append({"assigned_dealer_id", c.user.dealerId});
            if (c.user.isChennai() && !c.str("legacyTicketNo").isEmpty())
                fixed.append({"legacy_ticket_no", c.str("legacyTicketNo")});
            const QJsonObject crash = insertRow(c.db, QStringLiteral("crash_reports"), kReportCols, c.body, fixed);
            const qint64 id = crash.value("crashId").toInteger();
            c.db.exec(QStringLiteral("INSERT INTO crash_status_history (crash_id, to_status, changed_by, remarks) VALUES (?, 'REPORTED', ?, ?)"),
                      {id, c.user.id, QStringLiteral("Reported (%1)").arg(source)});
            c.audit(QStringLiteral("CRASH_REPORT"), QStringLiteral("crash"), id, {}, crash, {}, id);
            notifyRole(c.db, QStringLiteral("CHN_CRM_MANAGER"), 0, QStringLiteral("CRASH_REPORTED"), QStringLiteral("CRASH_REPORTED:%1:").arg(id),
                       id, 0, QStringLiteral("New crash %1").arg(crash.value("crashNo").toString()),
                       QStringLiteral("A crash was reported and is waiting to be acknowledged."));
            c.status = 201;
            QJsonObject detail = crashDetail(c, id);
            return QJsonObject{{"crash", detail}};
        });
    });

    m_http.route("/api/crashes", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.needAny({"crash.view_all", "crash.view_own"});
            const QVariant status = jsonBind(c.q("status")), search = jsonBind(c.q("search"));
            const QVariant dealer = bindId(c.q("dealerId").toLongLong());
            return QJsonObject{{"crashes", c.db.rows(QStringLiteral(
                "SELECT cr.crash_id, cr.crash_no, cr.legacy_ticket_no, cr.status, cr.crash_at, cr.created_at, cr.updated_at, cr.priority,"
                " cr.warranty_basis, cr.repair_category, cr.district, cr.state, cr.source, cr.row_version, d.serial_no, d.uin, d.model_code,"
                " cr.customer_id, cu.name AS customer_name, cr.assigned_dealer_id, dl.legal_name AS dealer_name"
                " FROM crash_reports cr JOIN drones d ON d.drone_id = cr.drone_id JOIN customers cu ON cu.customer_id = cr.customer_id"
                " LEFT JOIN dealers dl ON dl.dealer_id = cr.assigned_dealer_id"
                " WHERE (?::text IS NULL OR cr.status = ?::crash_status) AND (?::bigint IS NULL OR cr.assigned_dealer_id = ?::bigint)"
                " AND (?::text IS NULL OR cr.crash_no ILIKE '%' || ?::text || '%' OR d.serial_no ILIKE '%' || ?::text || '%'"
                "      OR d.uin ILIKE '%' || ?::text || '%' OR cu.name ILIKE '%' || ?::text || '%')"
                " ORDER BY cr.crash_id DESC LIMIT 500"),
                {status, status, dealer, dealer, search, search, search, search, search})}};
        });
    });

    m_http.route("/api/crashes/<arg>", Method::Get, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.needAny({"crash.view_all", "crash.view_own"});
            return QJsonObject{{"crash", crashDetail(c, id)}};
        });
    });

    // Chennai corrects the classification of a crash (ticket type, warranty basis, QC category ...).
    m_http.route("/api/crashes/<arg>", Method::Put, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.needAny({"crash.assign", "crash.approve_repair", "crash.qc"});
            const QJsonObject before = lockCrash(c, id);
            updateRow(c.db, QStringLiteral("crash_reports"), QStringLiteral("crash_id"), id, kChennaiEditCols, c.body);
            c.db.exec(QStringLiteral("UPDATE crash_reports SET row_version = row_version + 1, updated_at = now() WHERE crash_id = ?"), {id});
            c.audit(QStringLiteral("CRASH_EDIT"), QStringLiteral("crash"), id, before, c.body, {}, id);
            return QJsonObject{{"crash", crashDetail(c, id)}};
        });
    });

    m_http.route("/api/crashes/<arg>/duplicate", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.need("crash.assign");
            const QJsonObject crash = lockCrash(c, id);
            requireStatus(crash, {"REPORTED"});
            const qint64 original = c.num("duplicateOfCrashId");
            if (!original || original == id || !c.db.scalar(QStringLiteral("SELECT 1 FROM crash_reports WHERE crash_id = ?"), {original}).isValid())
                fail(400, QStringLiteral("Choose the crash this one duplicates."));
            c.db.exec(QStringLiteral("UPDATE crash_reports SET duplicate_of_crash_id = ? WHERE crash_id = ?"), {original, id});
            changeCrashStatus(c, crash, QStringLiteral("DUPLICATE"), c.str("remarks"));
            return QJsonObject{{"crash", crashDetail(c, id)}};
        });
    });

    // Chennai assigns (or re-assigns) an authorised dealer.
    m_http.route("/api/crashes/<arg>/assign", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.need("crash.assign");
            const QJsonObject crash = lockCrash(c, id);
            requireStatus(crash, {"ACKNOWLEDGED", "DEALER_ASSIGNED", "BLOCKED"});
            const qint64 dealerId = c.num("dealerId"), engineerId = c.num("engineerId");
            const QJsonObject dealer = c.db.row(QStringLiteral("SELECT legal_name, is_authorized, status FROM dealers WHERE dealer_id = ?"), {dealerId});
            if (dealer.isEmpty() || !dealer.value("isAuthorized").toBool() || dealer.value("status").toString() != QLatin1String("ACTIVE"))
                fail(400, QStringLiteral("Choose an active, authorised dealer."));
            if (engineerId && !c.db.scalar(QStringLiteral("SELECT 1 FROM engineers WHERE engineer_id = ? AND dealer_id = ?"), {engineerId, dealerId}).isValid())
                fail(400, QStringLiteral("That engineer does not belong to the chosen dealer."));
            c.db.exec(QStringLiteral("UPDATE dealer_assignments SET released_at = now() WHERE crash_id = ? AND released_at IS NULL"), {id});
            c.db.exec(QStringLiteral("INSERT INTO dealer_assignments (crash_id, dealer_id, engineer_id, assigned_by, appointment_at, reason)"
                                     " VALUES (?,?,?,?,?::timestamptz,?)"),
                      {id, dealerId, bindId(engineerId), c.user.id, jsonBind(c.body.value("appointmentAt")), jsonBind(c.body.value("reason"))});
            c.db.exec(QStringLiteral("UPDATE crash_reports SET assigned_dealer_id = ?, assigned_engineer_id = ? WHERE crash_id = ?"),
                      {dealerId, bindId(engineerId), id});
            changeCrashStatus(c, crash, QStringLiteral("DEALER_ASSIGNED"),
                              QStringLiteral("Assigned to %1. %2").arg(dealer.value("legalName").toString(), c.str("reason")).trimmed());
            notifyRole(c.db, QStringLiteral("DEALER_ADMIN"), dealerId, QStringLiteral("CRASH_ASSIGNED"),
                       QStringLiteral("CRASH_ASSIGNED:%1:%2:").arg(id).arg(crash.value("rowVersion").toInt()), id, 0,
                       QStringLiteral("Crash %1 assigned to you").arg(crash.value("crashNo").toString()),
                       QStringLiteral("Please arrange the field inspection."));
            return QJsonObject{{"crash", crashDetail(c, id)}};
        });
    });

    // Field inspection by the assigned dealer. Saved as often as needed; "submit": true sends
    // the assessment to Chennai. Carries a clientRef so an offline retry is harmless.
    m_http.route("/api/crashes/<arg>/inspection", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.need("crash.inspect");
            if (!c.str("clientRef").isEmpty()
                && c.db.scalar(QStringLiteral("SELECT 1 FROM field_inspections WHERE client_ref = ?::uuid AND crash_id = ? AND submitted_at IS NOT NULL"),
                               {c.str("clientRef"), id}).isValid())
                return QJsonObject{{"crash", crashDetail(c, id)}, {"alreadySubmitted", true}};
            QJsonObject crash = lockCrash(c, id);
            requireStatus(crash, {"DEALER_ASSIGNED", "FIELD_INSPECTION"});

            static const QList<Col> cols{{"engineerId", "engineer_id", "bigint"}, {"arrivedAt", "arrived_at", "timestamptz"},
                {"latitude", "latitude", "numeric"}, {"longitude", "longitude", "numeric"}, {"droneCondition", "drone_condition", "text"},
                {"findings", "findings", "text"}, {"remarks", "remarks", "text"}, {"clientRef", "client_ref", "uuid"}};
            qint64 inspectionId = c.db.scalar(QStringLiteral("SELECT inspection_id FROM field_inspections WHERE crash_id = ? AND submitted_at IS NULL"), {id}).toLongLong();
            if (inspectionId)
                updateRow(c.db, QStringLiteral("field_inspections"), QStringLiteral("inspection_id"), inspectionId, cols, c.body);
            else
                inspectionId = insertRow(c.db, QStringLiteral("field_inspections"), cols, c.body, {{"crash_id", id}}).value("inspectionId").toInteger();
            if (c.body.contains("items")) {
                c.db.exec(QStringLiteral("DELETE FROM inspection_findings WHERE inspection_id = ?"), {inspectionId});
                for (const QJsonValue &v : c.body.value("items").toArray()) {
                    const QJsonObject item = v.toObject();
                    c.db.exec(QStringLiteral("INSERT INTO inspection_findings (inspection_id, component_id, action, qty, note) VALUES (?,?,?,?::numeric,?)"),
                              {inspectionId, item.value("componentId").toInteger(), item.value("action").toString(),
                               jsonBind(item.value("qty")), jsonBind(item.value("note"))});
                }
            }
            updateRow(c.db, QStringLiteral("crash_reports"), QStringLiteral("crash_id"), id, kClassifyCols, c.body);
            if (crash.value("status").toString() == QLatin1String("DEALER_ASSIGNED")) {
                c.db.exec(QStringLiteral("UPDATE dealer_assignments SET acknowledged_at = coalesce(acknowledged_at, now())"
                                         " WHERE crash_id = ? AND released_at IS NULL"), {id});
                changeCrashStatus(c, crash, QStringLiteral("FIELD_INSPECTION"), {});
                crash.insert("status", QStringLiteral("FIELD_INSPECTION"));
            }
            if (c.body.value("submit").toBool()) {
                const QJsonObject saved = c.db.row(QStringLiteral(
                    "SELECT findings, (SELECT count(*) FROM inspection_findings f WHERE f.inspection_id = i.inspection_id) AS items"
                    " FROM field_inspections i WHERE inspection_id = ?"), {inspectionId});
                if (saved.value("findings").toString().isEmpty() && saved.value("items").toInt() == 0)
                    fail(400, QStringLiteral("Write the findings or list the damaged components before submitting."));
                c.db.exec(QStringLiteral("UPDATE field_inspections SET submitted_at = now() WHERE inspection_id = ?"), {inspectionId});
                // Warranty basis, when the dealer gave none: from the drone's AMC and warranty dates on the crash day.
                c.db.exec(QStringLiteral(
                    "UPDATE crash_reports cr SET warranty_basis = CASE WHEN d.amc_expiry >= cr.crash_at::date THEN 'AMC'"
                    " WHEN d.warranty_expiry >= cr.crash_at::date THEN 'IN_WARRANTY' ELSE 'OUT_OF_WARRANTY' END::warranty_basis"
                    " FROM drones d WHERE d.drone_id = cr.drone_id AND cr.crash_id = ? AND cr.warranty_basis IS NULL"), {id});
                changeCrashStatus(c, crash, QStringLiteral("ASSESSMENT_SUBMITTED"), c.str("remarks"));
                notifyRole(c.db, QStringLiteral("CHN_CRM_MANAGER"), 0, QStringLiteral("ASSESSMENT_SUBMITTED"),
                           QStringLiteral("ASSESSMENT:%1:%2:").arg(id).arg(inspectionId), id, 0,
                           QStringLiteral("Assessment for %1").arg(crash.value("crashNo").toString()),
                           QStringLiteral("The dealer submitted the field assessment. Approve or reject the repair."));
            }
            return QJsonObject{{"crash", crashDetail(c, id)}};
        });
    });

    // Chennai approves or rejects the repair after reading the assessment.
    m_http.route("/api/crashes/<arg>/repair-decision", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            c.need("crash.approve_repair");
            const QJsonObject crash = lockCrash(c, id);
            requireStatus(crash, {"ASSESSMENT_SUBMITTED"});
            const bool approve = c.body.value("approve").toBool();
            if (!approve && c.str("remarks").isEmpty())
                fail(400, QStringLiteral("Give the reason for rejecting the repair."));
            updateRow(c.db, QStringLiteral("crash_reports"), QStringLiteral("crash_id"), id, kChennaiEditCols, c.body);
            c.db.exec(QStringLiteral("INSERT INTO approval_records (entity_type, entity_id, action, actor_id, remarks, key_id)"
                                     " VALUES ('CRASH_REPAIR', ?, ?, ?, ?, ?)"),
                      {id, approve ? QStringLiteral("APPROVE") : QStringLiteral("REJECT"), c.user.id, jsonBind(c.body.value("remarks")), bindId(c.user.keyId)});
            changeCrashStatus(c, crash, approve ? QStringLiteral("REPAIR_APPROVED") : QStringLiteral("REJECTED"), c.str("remarks"));
            notifyRole(c.db, QStringLiteral("DEALER_ADMIN"), crash.value("assignedDealerId").toInteger(), QStringLiteral("REPAIR_DECISION"),
                       QStringLiteral("REPAIR_DECISION:%1:").arg(id), id, 0,
                       QStringLiteral("Crash %1: repair %2").arg(crash.value("crashNo").toString(), approve ? QStringLiteral("approved") : QStringLiteral("rejected")),
                       c.str("remarks").isEmpty() ? QStringLiteral("You can start the repair.") : c.str("remarks"));
            return QJsonObject{{"crash", crashDetail(c, id)}};
        });
    });

    // The remaining arrows of the state diagram.
    m_http.route("/api/crashes/<arg>/status", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [this, id](Ctx &c) {
            const QJsonObject crash = lockCrash(c, id);
            const QString from = crash.value("status").toString(), to = c.str("to");
            const Transition *match = nullptr;
            for (const Transition &t : kTransitions)
                if (from == QLatin1String(t.from) && to == QLatin1String(t.to))
                    match = &t;
            if (!match)
                fail(409, QStringLiteral("A crash cannot go from %1 to %2.").arg(from, to));
            if (!c.can(match->permission) && !(match->altPermission && c.can(match->altPermission)))
                fail(403, QStringLiteral("Your role does not allow this."));
            const bool qcFailed = from == QLatin1String("QC_PENDING") && to == QLatin1String("REPAIR_IN_PROGRESS");
            if ((to == QLatin1String("BLOCKED") || qcFailed) && c.str("remarks").isEmpty())
                fail(400, QStringLiteral("Give the reason."));
            if (c.can("crash.qc"))
                updateRow(c.db, QStringLiteral("crash_reports"), QStringLiteral("crash_id"), id,
                          {{"qcCategory", "qc_category", "text"}, {"qcRemarks", "qc_remarks", "text"},
                           {"causeCategory", "cause_category", "text"}, {"resolution", "resolution", "text"}}, c.body);
            else if (c.can("crash.update_repair"))
                updateRow(c.db, QStringLiteral("crash_reports"), QStringLiteral("crash_id"), id, {{"resolution", "resolution", "text"}}, c.body);
            changeCrashStatus(c, crash, to, c.str("remarks"));
            return QJsonObject{{"crash", crashDetail(c, id)}};
        });
    });
}
