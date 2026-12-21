// Master data: dealers, customers, drones, models, components, prices, warehouses, engineers.
#include "ApiServer.h"
#include "PriceImport.h"
#include "MastersImport.h"
#include "PartArt.h"

#include <QHttpServerRequest>
#include <QSqlQuery>
#include <cmath>
#include <QDate>

using Method = QHttpServerRequest::Method;

namespace {

const QList<Col> kDealerCols{{"dealerCode", "dealer_code", "text"}, {"legalName", "legal_name", "text"},
    {"contactPerson", "contact_person", "text"}, {"mobile", "mobile", "text"}, {"email", "email", "text"},
    {"gstin", "gstin", "text"}, {"address", "address", "text"}, {"latitude", "latitude", "numeric"},
    {"longitude", "longitude", "numeric"}, {"initialInvestment", "initial_investment", "numeric"},
    {"isAuthorized", "is_authorized", "boolean"}, {"status", "status", "text"}};
const QList<Col> kCustomerCols{{"customerCode", "customer_code", "text"}, {"customerType", "customer_type", "customer_type"},
    {"name", "name", "text"}, {"parentCustomerId", "parent_customer_id", "bigint"}, {"gstin", "gstin", "text"},
    {"contactPerson", "contact_person", "text"}, {"mobile", "mobile", "text"}, {"email", "email", "text"},
    {"address", "address", "text"}, {"district", "district", "text"}, {"state", "state", "text"},
    {"postalCode", "postal_code", "text"}, {"region", "region", "text"}, {"homeDealerId", "home_dealer_id", "bigint"}};
const QList<Col> kDroneCols{{"uin", "uin", "text"}, {"serialNo", "serial_no", "text"}, {"modelCode", "model_code", "text"},
    {"customerId", "customer_id", "bigint"}, {"soldViaDealerId", "sold_via_dealer_id", "bigint"},
    {"saleInvoiceDate", "sale_invoice_date", "date"}, {"warrantyYears", "warranty_years", "numeric"},
    {"warrantyExpiry", "warranty_expiry", "date"}, {"amcExpiry", "amc_expiry", "date"}};
const QList<Col> kComponentCols{{"materialCode", "material_code", "text"}, {"description", "description", "text"},
    {"hsnCode", "hsn_code", "text"}, {"uom", "uom", "text"}, {"isSerialised", "is_serialised", "boolean"},
    {"minStockQty", "min_stock_qty", "numeric"}, {"reorderLevel", "reorder_level", "numeric"}, {"isActive", "is_active", "boolean"}};
const QList<Col> kWarehouseCols{{"warehouseCode", "warehouse_code", "text"}, {"owner", "owner", "warehouse_owner"},
    {"dealerId", "dealer_id", "bigint"}, {"name", "name", "text"}, {"sapPlant", "sap_plant", "text"},
    {"sapStorageLoc", "sap_storage_loc", "text"}, {"contactPerson", "contact_person", "text"}, {"mobile", "mobile", "text"},
    {"email", "email", "text"}, {"address", "address", "text"}, {"latitude", "latitude", "numeric"},
    {"longitude", "longitude", "numeric"}, {"isActive", "is_active", "boolean"}};
const QList<Col> kEngineerCols{{"engineerCode", "engineer_code", "text"}, {"userId", "user_id", "bigint"}, {"name", "name", "text"},
    {"dealerId", "dealer_id", "bigint"}, {"engineerType", "engineer_type", "text"}, {"licenceCategory", "licence_category", "text"},
    {"rpcNo", "rpc_no", "text"}, {"oemTrained", "oem_trained", "boolean"}, {"dateOfJoining", "date_of_joining", "date"}};

const char kDealerSelect[] =
    "SELECT d.*, (SELECT coalesce(json_agg(json_build_object('sap_vendor_code', s.sap_vendor_code, 'label', s.label,"
    " 'is_active', s.is_active) ORDER BY s.sap_vendor_code), '[]') FROM dealer_sap_codes s WHERE s.dealer_id = d.dealer_id) AS sap_codes"
    " FROM dealers d ";
const char kDroneSelect[] =
    "SELECT d.*, m.model_name, cu.name AS customer_name, cu.customer_type, w.warranty_status"
    " FROM drones d JOIN drone_models m USING (model_code) JOIN drone_warranty w USING (drone_id)"
    " LEFT JOIN customers cu ON cu.customer_id = d.customer_id ";

// Generated CRM codes: DLR-0001, CUST-0001.
QJsonObject withCode(Ctx &c, const char *table, const char *idCol, const char *codeKey, const char *prefix)
{
    QJsonObject body = c.body;
    const qint64 id = c.db.scalar(QStringLiteral("SELECT nextval(pg_get_serial_sequence('crm.%1', '%2'))")
                                      .arg(QLatin1String(table), QLatin1String(idCol))).toLongLong();
    if (c.str(codeKey).isEmpty())
        body.insert(QLatin1String(codeKey), QStringLiteral("%1-%2").arg(QLatin1String(prefix)).arg(id, 4, 10, QLatin1Char('0')));
    body.insert(QStringLiteral("__id"), id);
    return body;
}

} // namespace

void ApiServer::registerMasterRoutes()
{
    // --- reference lists -------------------------------------------------------
    m_http.route("/api/meta", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [this](Ctx &c) {
            QJsonObject meta = c.db.row(QStringLiteral(
                "SELECT enum_range(NULL::crash_status) AS crash_statuses, enum_range(NULL::invoice_status) AS invoice_statuses,"
                " enum_range(NULL::warranty_basis) AS warranty_bases, enum_range(NULL::customer_type) AS customer_types,"
                " enum_range(NULL::ledger_category) AS ledger_categories, enum_range(NULL::stock_ownership) AS stock_ownerships,"
                " enum_range(NULL::inv_txn_type) AS inventory_txn_types, enum_range(NULL::request_status) AS request_statuses"));
            // Allowed values taken from the current CRM ticket sheet (see schema.sql comments).
            meta.insert("ticketTypes", QJsonArray{"Demo", "Handholding", "Service", "Preventive Maintenance", "Service On Wheels", "Battery", "Charger"});
            meta.insert("repairCategories", QJsonArray{"L1", "L2", "L3", "Insurance"});
            meta.insert("priorities", QJsonArray{"High", "Medium", "Low"});
            meta.insert("causeCategories", QJsonArray{"Productive", "Unproductive"});
            meta.insert("qcCategories", QJsonArray{"Pilot Error", "PM/HHT/DEMO", "Not a Complaint", "Component Failure", "Electrical Component Failure"});
            meta.insert("serviceChargeTypes", QJsonArray{"INSPECTION", "REPAIR", "LABOUR", "TECHNICIAN", "OTHER"});
            meta.insert("allowanceCategories", QJsonArray{"TRAVEL", "FOOD", "ACCOMMODATION", "OTHER_EXPENSE"});
            meta.insert("sla", QJsonObject{{"targetDays", m_slaTargetDays}, {"bands", m_slaBands}, {"escalations", m_slaEscalations}});
            return meta;
        });
    });

    // --- dealers ---------------------------------------------------------------
    m_http.route("/api/dealers", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            if (c.user.isCustomer())
                fail(403, QStringLiteral("Your role does not allow this."));
            return QJsonObject{{"dealers", c.db.rows(QLatin1String(kDealerSelect)
                + QStringLiteral("WHERE ?::boolean OR d.dealer_id = ?::bigint ORDER BY d.legal_name"),
                {c.user.isChennai(), bindId(c.user.dealerId)})}};
        });
    });
    m_http.route("/api/dealers", Method::Post, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.need("master.manage");
            const QJsonObject body = withCode(c, "dealers", "dealer_id", "dealerCode", "DLR");
            const QJsonObject d = insertRow(c.db, QStringLiteral("dealers"), kDealerCols, body, {{"dealer_id", body.value("__id").toInteger()}});
            c.audit(QStringLiteral("CREATE"), QStringLiteral("dealer"), d.value("dealerId").toInteger(), {}, d);
            c.status = 201;
            return QJsonObject{{"dealer", d}};
        });
    });
    m_http.route("/api/dealers/<arg>", Method::Put, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.need("master.manage");
            const QJsonObject before = found(c.db.row(QStringLiteral("SELECT * FROM dealers WHERE dealer_id = ? FOR UPDATE"), {id}), QStringLiteral("Dealer"));
            const QJsonObject d = updateRow(c.db, QStringLiteral("dealers"), QStringLiteral("dealer_id"), id, kDealerCols, c.body);
            c.db.exec(QStringLiteral("UPDATE dealers SET updated_at = now() WHERE dealer_id = ?"), {id});
            c.audit(QStringLiteral("UPDATE"), QStringLiteral("dealer"), id, before, d);
            return QJsonObject{{"dealer", d}};
        });
    });
    // A dealer can hold several SAP vendor codes; the code is picked on each invoice.
    m_http.route("/api/dealers/<arg>/sap-codes", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.need("master.manage");
            if (c.str("sapVendorCode").isEmpty())
                fail(400, QStringLiteral("Enter the SAP vendor code."));
            c.db.exec(QStringLiteral("INSERT INTO dealer_sap_codes (dealer_id, sap_vendor_code, label, is_active) VALUES (?,?,?,?::boolean)"
                                     " ON CONFLICT (dealer_id, sap_vendor_code) DO UPDATE SET label = EXCLUDED.label, is_active = EXCLUDED.is_active"),
                      {id, c.str("sapVendorCode"), jsonBind(c.body.value("label")), c.body.value("isActive").toBool(true)});
            c.audit(QStringLiteral("SAP_CODE"), QStringLiteral("dealer"), id, {}, c.body);
            return QJsonObject{{"dealer", c.db.row(QLatin1String(kDealerSelect) + QStringLiteral("WHERE d.dealer_id = ?"), {id})}};
        });
    });

    // --- customers -------------------------------------------------------------
    m_http.route("/api/customers", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            if (c.user.isDealer())
                fail(403, QStringLiteral("Your role does not allow this."));
            return QJsonObject{{"customers", c.db.rows(QStringLiteral(
                "SELECT cu.*, (SELECT count(*) FROM drones d WHERE d.customer_id = cu.customer_id) AS drone_count FROM customers cu"
                " WHERE (?::boolean OR cu.customer_id = ?::bigint)"
                " AND (?::text IS NULL OR cu.name ILIKE '%' || ?::text || '%' OR cu.customer_code ILIKE '%' || ?::text || '%') ORDER BY cu.name"),
                {c.user.isChennai(), bindId(c.user.customerId), jsonBind(c.q("search")), jsonBind(c.q("search")), jsonBind(c.q("search"))})}};
        });
    });
    m_http.route("/api/customers", Method::Post, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.need("master.manage");
            const QJsonObject body = withCode(c, "customers", "customer_id", "customerCode", "CUST");
            const QJsonObject cu = insertRow(c.db, QStringLiteral("customers"), kCustomerCols, body, {{"customer_id", body.value("__id").toInteger()}});
            c.audit(QStringLiteral("CREATE"), QStringLiteral("customer"), cu.value("customerId").toInteger(), {}, cu);
            c.status = 201;
            return QJsonObject{{"customer", cu}};
        });
    });
    m_http.route("/api/customers/<arg>", Method::Put, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.need("master.manage");
            const QJsonObject before = found(c.db.row(QStringLiteral("SELECT * FROM customers WHERE customer_id = ? FOR UPDATE"), {id}), QStringLiteral("Customer"));
            const QJsonObject cu = updateRow(c.db, QStringLiteral("customers"), QStringLiteral("customer_id"), id, kCustomerCols, c.body);
            c.audit(QStringLiteral("UPDATE"), QStringLiteral("customer"), id, before, cu);
            return QJsonObject{{"customer", cu}};
        });
    });

    // --- drones (warranty status is always computed from the expiry date) -------
    m_http.route("/api/drones", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            const QVariant search = jsonBind(c.q("search"));
            if (c.user.isDealer()) {
                // A dealer finds a drone by scanning or typing its exact UIN or serial number.
                if (search.isNull())
                    fail(400, QStringLiteral("Enter the drone's UIN or serial number."));
                return QJsonObject{{"drones", c.db.rows(QLatin1String(kDroneSelect)
                    + QStringLiteral("WHERE upper(d.serial_no) = upper(?::text) OR upper(d.uin) = upper(?::text)"), {search, search})}};
            }
            return QJsonObject{{"drones", c.db.rows(QLatin1String(kDroneSelect) + QStringLiteral(
                "WHERE (?::boolean OR d.customer_id = ?::bigint) AND (?::bigint IS NULL OR d.customer_id = ?::bigint)"
                " AND (?::text IS NULL OR d.serial_no ILIKE '%' || ?::text || '%' OR d.uin ILIKE '%' || ?::text || '%')"
                " ORDER BY d.serial_no LIMIT 1000"),
                {c.user.isChennai(), bindId(c.user.customerId), bindId(c.q("customerId").toLongLong()),
                 bindId(c.q("customerId").toLongLong()), search, search, search})}};
        });
    });
    m_http.route("/api/drones", Method::Post, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.need("master.manage");
            const QJsonObject d = insertRow(c.db, QStringLiteral("drones"), kDroneCols, c.body);
            const qint64 id = d.value("droneId").toInteger();
            // Decision of 18 Dec: warranty ends on the sale invoice date plus 366 days (per warranty year).
            c.db.exec(QStringLiteral("UPDATE drones SET warranty_expiry = sale_invoice_date + round(366 * warranty_years)::int"
                                     " WHERE drone_id = ? AND warranty_expiry IS NULL AND sale_invoice_date IS NOT NULL"), {id});
            c.audit(QStringLiteral("CREATE"), QStringLiteral("drone"), id, {}, d);
            c.status = 201;
            return QJsonObject{{"drone", c.db.row(QLatin1String(kDroneSelect) + QStringLiteral("WHERE d.drone_id = ?"), {id})}};
        });
    });
    m_http.route("/api/drones/<arg>", Method::Put, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.need("master.manage");
            const QJsonObject before = found(c.db.row(QStringLiteral("SELECT * FROM drones WHERE drone_id = ? FOR UPDATE"), {id}), QStringLiteral("Drone"));
            const QJsonObject d = updateRow(c.db, QStringLiteral("drones"), QStringLiteral("drone_id"), id, kDroneCols, c.body);
            c.audit(QStringLiteral("UPDATE"), QStringLiteral("drone"), id, before, d);
            return QJsonObject{{"drone", c.db.row(QLatin1String(kDroneSelect) + QStringLiteral("WHERE d.drone_id = ?"), {id})}};
        });
    });

    m_http.route("/api/models", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            return QJsonObject{{"models", c.db.rows(QStringLiteral("SELECT * FROM drone_models ORDER BY segment, model_code"))}};
        });
    });
    m_http.route("/api/models", Method::Post, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.need("master.manage");
            const QJsonObject m = insertRow(c.db, QStringLiteral("drone_models"),
                {{"modelCode", "model_code", "text"}, {"modelName", "model_name", "text"}, {"segment", "segment", "text"},
                 {"productCategory", "product_category", "text"}}, c.body);
            c.audit(QStringLiteral("CREATE"), QStringLiteral("drone_model"), m.value("modelCode").toString(), {}, m);
            c.status = 201;
            return QJsonObject{{"model", m}};
        });
    });

    // --- components (no prices here; see /api/prices) --------------------------
    m_http.route("/api/components", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            const QVariant search = jsonBind(c.q("search")), model = jsonBind(c.q("modelCode"));
            return QJsonObject{{"components", c.db.rows(QStringLiteral(
                "SELECT co.*, coalesce((SELECT extract(epoch FROM ci.updated_at)::bigint FROM component_images ci WHERE ci.component_id = co.component_id), 0) AS image_version"
                " FROM components co WHERE (?::text IS NULL OR co.material_code ILIKE '%' || ?::text || '%'"
                "  OR co.description ILIKE '%' || ?::text || '%' OR EXISTS (SELECT 1 FROM component_aliases a"
                "     WHERE a.component_id = co.component_id AND a.alias ILIKE '%' || ?::text || '%'))"
                " AND (?::text IS NULL OR EXISTS (SELECT 1 FROM component_models cm WHERE cm.component_id = co.component_id AND cm.model_code = ?::text))"
                " ORDER BY co.material_code LIMIT 2000"), {search, search, search, search, model, model})}};
        });
    });
    m_http.route("/api/components", Method::Post, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.need("master.manage");
            const QJsonObject co = insertRow(c.db, QStringLiteral("components"), kComponentCols, c.body);
            c.audit(QStringLiteral("CREATE"), QStringLiteral("component"), co.value("componentId").toInteger(), {}, co);
            c.status = 201;
            return QJsonObject{{"component", co}};
        });
    });
    m_http.route("/api/components/<arg>", Method::Put, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.need("master.manage");
            const QJsonObject before = found(c.db.row(QStringLiteral("SELECT * FROM components WHERE component_id = ? FOR UPDATE"), {id}), QStringLiteral("Component"));
            const QJsonObject co = updateRow(c.db, QStringLiteral("components"), QStringLiteral("component_id"), id, kComponentCols, c.body);
            c.audit(QStringLiteral("UPDATE"), QStringLiteral("component"), id, before, co);
            return QJsonObject{{"component", co}};
        });
    });
    m_http.route("/api/service-activities", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            return QJsonObject{{"serviceActivities", c.db.rows(QStringLiteral("SELECT * FROM service_activities ORDER BY name"))}};
        });
    });

    // The picture of a material: the uploaded photo, or a drawn illustration while there is none.
    // No sign-in is needed (an image element cannot send one, and a part picture gives nothing away).
    m_http.route("/api/components/<arg>/image", Method::Get, [this](qint64 id) {
        QByteArray data;
        QByteArray mime;
        try {
            m_db->begin();
            QSqlQuery q = m_db->exec(QStringLiteral("SELECT ci.image, ci.mime, co.material_code, co.description FROM components co"
                                                    " LEFT JOIN component_images ci USING (component_id) WHERE co.component_id = ?"), {id});
            const bool found = q.next();
            if (found && !q.value(0).isNull()) {
                data = q.value(0).toByteArray();
                mime = q.value(1).toString().toLatin1();
            } else if (found) {
                data = partPlaceholderSvg(q.value(3).toString(), q.value(2).toString());
                mime = "image/svg+xml";
            }
            q.finish();
            m_db->commit();
        } catch (const ApiError &) {
            m_db->rollback();
        }
        if (data.isEmpty())
            return QHttpServerResponse(QJsonObject{{"error", "Not found"}}, QHttpServerResponse::StatusCode::NotFound);
        QHttpServerResponse response(mime, data);
        QHttpHeaders headers = response.headers();
        headers.append("Cache-Control", "public, max-age=604800");   // the address carries the picture's version
        headers.append("X-Content-Type-Options", "nosniff");
        response.setHeaders(std::move(headers));
        return response;
    });
    m_http.route("/api/components/<arg>/image", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.need("master.manage");
            found(c.db.row(QStringLiteral("SELECT component_id FROM components WHERE component_id = ?"), {id}), QStringLiteral("Component"));
            const QByteArray image = QByteArray::fromBase64(c.str("image").toLatin1());
            // the kind of picture is read from its first bytes, not taken on trust
            const QString mime = image.startsWith("\xFF\xD8\xFF") ? QStringLiteral("image/jpeg")
                               : image.startsWith("\x89PNG\r\n\x1A\n") ? QStringLiteral("image/png") : QString();
            if (mime.isEmpty())
                fail(400, QStringLiteral("Choose a picture in JPEG or PNG format."));
            if (image.size() > 2 * 1024 * 1024)
                fail(413, QStringLiteral("The picture is larger than 2 MB. Choose a smaller one."));
            c.db.exec(QStringLiteral("INSERT INTO component_images (component_id, image, mime) VALUES (?, ?, ?)"
                                     " ON CONFLICT (component_id) DO UPDATE SET image = EXCLUDED.image, mime = EXCLUDED.mime, updated_at = now()"), {id, image, mime});
            c.audit(QStringLiteral("UPDATE"), QStringLiteral("component_image"), id, {}, QJsonObject{{"mime", mime}, {"bytes", image.size()}});
            return QJsonObject{{"imageVersion", c.db.scalar(QStringLiteral("SELECT extract(epoch FROM updated_at)::bigint FROM component_images WHERE component_id = ?"), {id}).toLongLong()}};
        });
    });
    m_http.route("/api/components/<arg>/image", Method::Delete, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.need("master.manage");
            if (c.db.exec(QStringLiteral("DELETE FROM component_images WHERE component_id = ?"), {id}).numRowsAffected() > 0)
                c.audit(QStringLiteral("DELETE"), QStringLiteral("component_image"), id);
            return QJsonObject{{"imageVersion", 0}};
        });
    });

    // Drones, customers, service partners and engineers from the "CRM Basic Details" workbook.
    m_http.route("/api/masters/import", Method::Post, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) { return importMasters(c); });
    });

    // --- price lists -----------------------------------------------------------
    m_http.route("/api/price-lists", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.needAny({"price.view_dealer", "price.manage"});
            return QJsonObject{{"priceLists", c.db.rows(QStringLiteral(
                "SELECT p.*, (SELECT count(*) FROM component_prices cp WHERE cp.price_list_id = p.price_list_id) AS price_count"
                " FROM price_lists p ORDER BY p.effective_from DESC, p.price_list_id DESC"))}};
        });
    });
    // Loads a price list from the Excel workbook (or its CSV export). Without "load": true nothing is
    // changed and the answer says what would be loaded. With it: materials are added (or their
    // description and HSN updated) and a DRAFT price list is created, which takes effect after approval.
    m_http.route("/api/price-lists/import", Method::Post, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.need("price.manage");
            const PriceTable table = readPriceTable(c.body);
            QStringList codes;
            for (const PriceRow &p : table.rows)
                codes << p.materialCode;
            const qint64 known = table.rows.isEmpty() ? 0 : c.db.scalar(QStringLiteral(
                "SELECT count(*) FROM components WHERE material_code = ANY(string_to_array(?, chr(31)))"), {codes.join(QChar(31))}).toLongLong();
            QJsonArray skipped, sample;
            for (int i = 0; i < qMin(50, int(table.skipped.size())); ++i)
                skipped << table.skipped.at(i);
            for (int i = 0; i < qMin(5, int(table.rows.size())); ++i) {
                const PriceRow &p = table.rows.at(i);
                sample << QJsonObject{{"materialCode", p.materialCode}, {"description", p.description}, {"dealerPrice", p.dealerPrice}, {"gstRate", p.gstRate},
                                      {"dealerMarginPct", p.marginPct}, {"customerPriceInclGst", std::round(p.dealerPrice * (1 + p.marginPct) * (1 + p.gstRate) * 100) / 100}};
            }
            QJsonObject out{{"sheet", table.sheet}, {"rowsInFile", table.dataRows}, {"toLoad", table.rows.size()}, {"newMaterials", table.rows.size() - known},
                            {"knownMaterials", known}, {"skipped", table.skipped.size()}, {"skippedRows", skipped}, {"sample", sample}, {"loaded", false}};
            if (!c.body.value(QLatin1String("load")).toBool())
                return out;
            if (table.rows.isEmpty())
                fail(400, QStringLiteral("No row of this file can be loaded."));
            const QString name = c.str("name").isEmpty() ? QStringLiteral("Price list %1").arg(QDate::currentDate().toString(Qt::ISODate)) : c.str("name");
            const QDate from = c.str("effectiveFrom").isEmpty() ? QDate::currentDate() : QDate::fromString(c.str("effectiveFrom"), Qt::ISODate);
            if (!from.isValid())
                fail(400, QStringLiteral("The start date is not a date."));
            const qint64 listId = c.db.scalar(QStringLiteral("INSERT INTO price_lists (name, effective_from) VALUES (?, ?) RETURNING price_list_id"), {name, from}).toLongLong();
            QHash<QString, qint64> activities;
            for (const PriceRow &p : table.rows) {
                const qint64 componentId = c.db.scalar(QStringLiteral(
                    "INSERT INTO components (material_code, description, hsn_code) VALUES (?, ?, ?)"
                    " ON CONFLICT (material_code) DO UPDATE SET description = EXCLUDED.description, hsn_code = COALESCE(EXCLUDED.hsn_code, components.hsn_code)"
                    " RETURNING component_id"), {p.materialCode, p.description, p.hsn.isEmpty() ? QVariant() : QVariant(p.hsn)}).toLongLong();
                qint64 activityId = 0;
                if (!p.activity.isEmpty()) {
                    if (!activities.contains(p.activity))
                        activities.insert(p.activity, c.db.scalar(QStringLiteral(
                            "INSERT INTO service_activities (name, std_hours) VALUES (?, ?) ON CONFLICT (name) DO UPDATE SET std_hours = EXCLUDED.std_hours RETURNING activity_id"),
                            {p.activity, p.hours}).toLongLong());
                    activityId = activities.value(p.activity);
                }
                c.db.exec(QStringLiteral("INSERT INTO component_prices (price_list_id, component_id, dealer_price, gst_rate, dealer_margin_pct, mrp_excl_gst, activity_id)"
                                         " VALUES (?, ?, ?, ?, ?, ?, ?)"),
                          {listId, componentId, p.dealerPrice, p.gstRate, p.marginPct, p.mrp < 0 ? QVariant() : QVariant(p.mrp), bindId(activityId)});
            }
            const QJsonObject list = c.db.row(QStringLiteral("SELECT * FROM price_lists WHERE price_list_id = ?"), {listId});
            c.audit(QStringLiteral("IMPORT"), QStringLiteral("price_list"), listId, {},
                    QJsonObject{{"name", name}, {"file", c.str("fileName")}, {"materials", table.rows.size()}, {"skipped", table.skipped.size()}});
            out.insert("loaded", true);
            out.insert("priceList", list);
            c.status = 201;
            return out;
        });
    });
    // A draft list takes effect only after approval.
    m_http.route("/api/price-lists/<arg>/approve", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.need("price.manage");
            const int n = c.db.exec(QStringLiteral("UPDATE price_lists SET status = 'APPROVED', approved_by = ?, approved_at = now()"
                                                   " WHERE price_list_id = ? AND status = 'DRAFT'"), {c.user.id, id}).numRowsAffected();
            if (n != 1)
                fail(409, QStringLiteral("Only a draft price list can be approved."));
            c.db.exec(QStringLiteral("INSERT INTO approval_records (entity_type, entity_id, action, actor_id, remarks, key_id)"
                                     " VALUES ('PRICE_LIST', ?, 'APPROVE', ?, ?, ?)"),
                      {id, c.user.id, jsonBind(c.body.value("remarks")), bindId(c.user.keyId)});
            c.audit(QStringLiteral("APPROVE"), QStringLiteral("price_list"), id);
            return QJsonObject{{"priceList", c.db.row(QStringLiteral("SELECT * FROM price_lists WHERE price_list_id = ?"), {id})}};
        });
    });
    // Prices of one list (default: the approved list in force today). What is returned depends
    // on the caller: customers and technicians never receive dealer price, margin or cost.
    m_http.route("/api/prices", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.needAny({"price.view_dealer", "price.view_customer"});
            qint64 listId = c.q("priceListId").toLongLong();
            if (!listId || !c.can("price.view_dealer"))
                listId = c.db.scalar(QStringLiteral(
                    "SELECT price_list_id FROM price_lists WHERE status = 'APPROVED' AND effective_from <= current_date"
                    " AND (effective_to IS NULL OR effective_to >= current_date) ORDER BY effective_from DESC, price_list_id DESC LIMIT 1")).toLongLong();
            QString cols = QStringLiteral("co.component_id, co.material_code, co.description, co.hsn_code, co.uom, cp.gst_rate, cp.customer_price_incl_gst,"
                                           " coalesce((SELECT extract(epoch FROM ci.updated_at)::bigint FROM component_images ci WHERE ci.component_id = co.component_id), 0) AS image_version");
            if (!c.user.isCustomer())
                cols += QStringLiteral(", cp.customer_basic_price, cp.mrp_excl_gst, cp.activity_id, sa.name AS activity_name, sa.std_hours");
            if (c.can("price.view_dealer"))
                cols += QStringLiteral(", cp.dealer_price, cp.dealer_margin_pct, cp.dealer_margin_amt");
            if (c.can("price.view_dealer") && c.user.isChennai())
                cols += QStringLiteral(", cp.procurement_cost"); // Dhaksha's own cost: Chennai only
            return QJsonObject{{"priceListId", listId ? QJsonValue(listId) : QJsonValue()},
                {"prices", c.db.rows(QStringLiteral("SELECT %1 FROM component_prices cp JOIN components co USING (component_id)"
                    " LEFT JOIN service_activities sa USING (activity_id) WHERE cp.price_list_id = ?"
                    " AND (?::text IS NULL OR co.material_code ILIKE '%' || ?::text || '%' OR co.description ILIKE '%' || ?::text || '%')"
                    " ORDER BY co.material_code").arg(cols),
                    {listId, jsonBind(c.q("search")), jsonBind(c.q("search")), jsonBind(c.q("search"))})}};
        });
    });

    // --- warehouses and engineers ------------------------------------------------
    m_http.route("/api/warehouses", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            if (c.user.isCustomer())
                fail(403, QStringLiteral("Your role does not allow this."));
            return QJsonObject{{"warehouses", c.db.rows(QStringLiteral(
                "SELECT w.*, d.legal_name AS dealer_name FROM warehouses w LEFT JOIN dealers d USING (dealer_id)"
                " WHERE ?::boolean OR w.dealer_id = ?::bigint ORDER BY w.owner, w.name"), {c.user.isChennai(), bindId(c.user.dealerId)})}};
        });
    });
    m_http.route("/api/warehouses", Method::Post, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.need("master.manage");
            const QJsonObject w = insertRow(c.db, QStringLiteral("warehouses"), kWarehouseCols, c.body);
            c.audit(QStringLiteral("CREATE"), QStringLiteral("warehouse"), w.value("warehouseId").toInteger(), {}, w);
            c.status = 201;
            return QJsonObject{{"warehouse", w}};
        });
    });
    m_http.route("/api/warehouses/<arg>", Method::Put, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.need("master.manage");
            const QJsonObject before = found(c.db.row(QStringLiteral("SELECT * FROM warehouses WHERE warehouse_id = ? FOR UPDATE"), {id}), QStringLiteral("Warehouse"));
            const QJsonObject w = updateRow(c.db, QStringLiteral("warehouses"), QStringLiteral("warehouse_id"), id, kWarehouseCols, c.body);
            c.audit(QStringLiteral("UPDATE"), QStringLiteral("warehouse"), id, before, w);
            return QJsonObject{{"warehouse", w}};
        });
    });
    m_http.route("/api/engineers", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            if (c.user.isCustomer())
                fail(403, QStringLiteral("Your role does not allow this."));
            return QJsonObject{{"engineers", c.db.rows(QStringLiteral(
                "SELECT e.*, d.legal_name AS dealer_name FROM engineers e LEFT JOIN dealers d USING (dealer_id)"
                " WHERE ?::boolean OR e.dealer_id = ?::bigint ORDER BY e.name"), {c.user.isChennai(), bindId(c.user.dealerId)})}};
        });
    });
    m_http.route("/api/engineers", Method::Post, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.need("master.manage");
            const QJsonObject e = insertRow(c.db, QStringLiteral("engineers"), kEngineerCols, c.body);
            c.audit(QStringLiteral("CREATE"), QStringLiteral("engineer"), e.value("engineerId").toInteger(), {}, e);
            c.status = 201;
            return QJsonObject{{"engineer", e}};
        });
    });

    // --- overview --------------------------------------------------------------
    // Row-level security scopes every figure: a dealer sees only its own numbers.
    m_http.route("/api/dashboard", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [this](Ctx &c) {
            c.need("report.view");
            QJsonObject out;
            out.insert("crashesByStatus", c.db.rows(QStringLiteral("SELECT status, count(*) AS count FROM crash_reports GROUP BY status ORDER BY status")));
            out.insert("invoicesByStatus", c.db.rows(QStringLiteral("SELECT status, count(*) AS count FROM crash_invoices GROUP BY status ORDER BY status")));
            // crash_invoices is named first so row-level security applies before the settlement view is read
            const QJsonArray open = c.db.rows(QStringLiteral(
                "SELECT i.invoice_id, i.dealer_id, d.legal_name AS dealer_name, current_date - i.first_submitted_at::date AS age_days,"
                " s.approved, s.paid, s.outstanding FROM crash_invoices i JOIN dealers d USING (dealer_id)"
                " JOIN invoice_settlement s USING (invoice_id)"
                " WHERE i.first_submitted_at IS NOT NULL AND i.status NOT IN ('FULLY_PAID', 'REJECTED')"));
            QJsonObject bands;
            QHash<qint64, QJsonObject> dealers;
            for (const QJsonValue &v : open) {
                const QJsonObject o = v.toObject();
                const QString band = slaBand(o.value("ageDays").toInt());
                bands.insert(band, bands.value(band).toInt() + 1);
                QJsonObject &d = dealers[o.value("dealerId").toInteger()];
                d.insert("dealerId", o.value("dealerId"));
                d.insert("dealerName", o.value("dealerName"));
                d.insert("openInvoices", d.value("openInvoices").toInt() + 1);
                d.insert("outstanding", d.value("outstanding").toDouble() + o.value("outstanding").toDouble());
            }
            QJsonArray byDealer;
            for (const QJsonObject &d : std::as_const(dealers))
                byDealer.append(d);
            out.insert("openInvoicesByBand", bands);
            out.insert("pendingByDealer", byDealer);
            return out;
        });
    });
}
