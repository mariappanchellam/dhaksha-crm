#include "MastersImport.h"
#include "ApiServer.h"
#include "XlsxReader.h"

#include <QDate>
#include <QHash>
#include <QJsonArray>
#include <QRegularExpression>
#include <QSet>

namespace {
QString norm(const QString &s) { return s.simplified(); }
QString key(const QString &s)
{
    QString k = s.toLower();
    k.remove(QRegularExpression(QStringLiteral("[^a-z0-9]")));
    return k;
}
QString cell(const QStringList &row, int i) { return i >= 0 && i < row.size() ? norm(row.at(i)) : QString(); }

// A code typed as a number comes out of Excel as "54010937" or "54010937.0".
QString code(const QString &text)
{
    static const QRegularExpression kWhole(QStringLiteral("^(\\d+)\\.0+$"));
    const auto m = kWhole.match(text);
    return m.hasMatch() ? m.captured(1) : text;
}

// Excel keeps a date as a day number (45291 = 2023-12-31); typed dates come as text.
QDate date(const QString &text)
{
    if (text.isEmpty())
        return {};
    bool ok = false;
    const double n = text.toDouble(&ok);
    if (ok && n > 20000 && n < 80000)
        return QDate(1899, 12, 30).addDays(qint64(n));
    for (const char *format : {"yyyy-MM-dd", "dd.MM.yyyy", "dd-MM-yyyy", "dd/MM/yyyy", "d.M.yyyy", "d-M-yyyy", "d/M/yyyy"}) {
        const QDate d = QDate::fromString(text.left(10), QLatin1String(format));
        if (d.isValid())
            return d;
    }
    return {};
}

const XlsxSheet *find(const QList<XlsxSheet> &sheets, const char *name)
{
    for (const XlsxSheet &s : sheets)
        if (s.name.trimmed().compare(QLatin1String(name), Qt::CaseInsensitive) == 0)
            return &s;
    return nullptr;
}

// One part of the answer: what a sheet holds.
struct Part {
    int found = 0, added = 0, known = 0, changed = 0;   // known = already there and the same; changed = already there, updated from the file
    QJsonArray skipped;
    void skip(int row, const QString &what, const QString &reason)
    {
        if (skipped.size() < 30)
            skipped << QJsonObject{{"row", row}, {"what", what}, {"reason", reason}};
        ++skippedCount;
    }
    int skippedCount = 0;
    QJsonObject json() const { return {{"found", found}, {"new", added}, {"known", known}, {"changed", changed}, {"skipped", skippedCount}, {"skippedRows", skipped}}; }
};

QString customerType(const QString &text)
{
    const QString k = key(text);
    if (k == "iffco") return QStringLiteral("IFFCO");
    if (k == "cil") return QStringLiteral("CIL");
    if (k == "cildidi") return QStringLiteral("CIL_DIDI");
    if (k == "rpto") return QStringLiteral("RPTO");
    if (k == "dealer") return QStringLiteral("DEALER_SALE");
    if (k == "itbp") return QStringLiteral("ITBP");
    if (k == "farmer") return QStringLiteral("FARMER");
    return QStringLiteral("OTHER");
}
} // namespace

QJsonObject importMasters(Ctx &c)
{
    c.need("master.manage");
    if (c.str("xlsx").isEmpty())
        fail(400, QStringLiteral("Choose the Basic Details workbook as an Excel (.xlsx) file."));
    QString error;
    const QList<XlsxSheet> sheets = readXlsx(QByteArray::fromBase64(c.str("xlsx").toLatin1()), &error);
    if (sheets.isEmpty())
        fail(400, error.isEmpty() ? QStringLiteral("This is not an Excel (.xlsx) workbook.") : error);
    const XlsxSheet *modelTypes = find(sheets, "Model Types"), *sp = find(sheets, "SP Name"),
                    *details = find(sheets, "Model Details"), *engineers = find(sheets, "Engineer Master");
    if (!modelTypes && !sp && !details && !engineers)
        fail(400, QStringLiteral("None of the sheets 'Model Details', 'SP Name', 'Engineer Master' or 'Model Types' was found in this file."));
    const bool load = c.body.value(QLatin1String("load")).toBool();
    Part models, dealers, sapCodes, customers, drones, engineerPart;

    // ---- drone models -------------------------------------------------------------------------
    QSet<QString> modelCodes;
    for (const QJsonValue &v : c.db.rows(QStringLiteral("SELECT model_code FROM drone_models")))
        modelCodes.insert(v.toObject().value(QLatin1String("modelCode")).toString());
    QSet<QString> modelNames;
    for (const QJsonValue &v : c.db.rows(QStringLiteral("SELECT model_name FROM drone_models")))
        modelNames.insert(key(v.toObject().value(QLatin1String("modelName")).toString()));
    auto addModel = [&](const QString &modelCode, QString name, QString segment) {
        if (modelCodes.contains(modelCode)) { ++models.known; return; }
        if (name.isEmpty() || modelNames.contains(key(name)))
            name = modelCode;                         // names must differ; the code always does
        if (!QStringList{"Agri", "Enterprise", "Defence", "Battery"}.contains(segment))
            segment = QStringLiteral("Agri");
        ++models.added;
        modelCodes.insert(modelCode);
        modelNames.insert(key(name));
        if (load)
            c.db.exec(QStringLiteral("INSERT INTO drone_models (model_code, model_name, segment) VALUES (?, ?, ?)"), {modelCode, name, segment});
    };
    if (modelTypes) {
        for (int r = 1; r < modelTypes->rows.size(); ++r) {
            const QStringList &row = modelTypes->rows.at(r);
            const QString segment = cell(row, 0), modelCode = cell(row, 1), name = cell(row, 2);
            if (modelCode.isEmpty())
                continue;
            ++models.found;
            if (segment.compare(QLatin1String("Battery"), Qt::CaseInsensitive) == 0) { models.skip(r + 1, modelCode, QStringLiteral("a battery, not a drone model")); continue; }
            addModel(modelCode, name, segment);
        }
    }

    // ---- service partners become dealers; a partner with several SP codes keeps all of them ----
    QHash<QString, qint64> dealerByName;            // normalised name -> dealer_id (0 = would be created)
    for (const QJsonValue &v : c.db.rows(QStringLiteral("SELECT dealer_id, legal_name FROM dealers")))
        dealerByName.insert(key(v.toObject().value(QLatin1String("legalName")).toString()), v.toObject().value(QLatin1String("dealerId")).toInteger());
    QSet<QString> knownSap;
    for (const QJsonValue &v : c.db.rows(QStringLiteral("SELECT sap_vendor_code FROM dealer_sap_codes")))
        knownSap.insert(v.toObject().value(QLatin1String("sapVendorCode")).toString());
    if (sp) {
        for (int r = 1; r < sp->rows.size(); ++r) {
            const QStringList &row = sp->rows.at(r);
            const QString sap = code(cell(row, 0)), name = cell(row, 1);
            if (sap.isEmpty() && name.isEmpty())
                continue;
            ++sapCodes.found;
            if (name.isEmpty()) { sapCodes.skip(r + 1, sap, QStringLiteral("no service partner name")); continue; }
            if (!dealerByName.contains(key(name))) {
                ++dealers.found; ++dealers.added;
                qint64 id = 0;
                if (load) {
                    id = c.db.scalar(QStringLiteral("SELECT nextval(pg_get_serial_sequence('crm.dealers', 'dealer_id'))")).toLongLong();
                    c.db.exec(QStringLiteral("INSERT INTO dealers (dealer_id, dealer_code, legal_name, is_authorized) VALUES (?, ?, ?, true)"),
                              {id, QStringLiteral("DLR-%1").arg(id, 4, 10, QLatin1Char('0')), name});
                }
                dealerByName.insert(key(name), id);
            }
            if (sap.isEmpty()) { sapCodes.skip(r + 1, name, QStringLiteral("no SP code")); continue; }
            if (knownSap.contains(sap)) { ++sapCodes.known; continue; }
            knownSap.insert(sap);
            ++sapCodes.added;
            if (load)
                c.db.exec(QStringLiteral("INSERT INTO dealer_sap_codes (dealer_id, sap_vendor_code) VALUES (?, ?)"), {dealerByName.value(key(name)), sap});
        }
        dealers.known = int(dealerByName.size()) - dealers.added;
    }

    // ---- drones and their customers ("Model Details": one row per drone) -----------------------
    if (details && !details->rows.isEmpty()) {
        QHash<QString, QList<int>> col;
        const QStringList &header = details->rows.first();
        for (int i = 0; i < header.size(); ++i)
            col[norm(header.at(i)).toLower()].append(i);
        auto at = [&](const QStringList &row, const char *name) { return col.contains(QLatin1String(name)) ? cell(row, col.value(QLatin1String(name)).first()) : QString(); };
        for (const char *needed : {"serial number", "customer name", "model"})
            if (!col.contains(QLatin1String(needed)))
                fail(400, QStringLiteral("The sheet 'Model Details' needs the column '%1'.").arg(QLatin1String(needed)));
        QHash<QString, qint64> customerByName;
        QHash<QString, QString> customerTypeByName;      // as stored, to see what a newer file changes
        for (const QJsonValue &v : c.db.rows(QStringLiteral("SELECT customer_id, name, customer_type::text AS customer_type FROM customers"))) {
            customerByName.insert(key(v.toObject().value(QLatin1String("name")).toString()), v.toObject().value(QLatin1String("customerId")).toInteger());
            customerTypeByName.insert(key(v.toObject().value(QLatin1String("name")).toString()), v.toObject().value(QLatin1String("customerType")).toString());
        }
        const int customersBefore = int(customerByName.size());
        QSet<QString> serials, uins;
        QHash<QString, QJsonObject> droneBySerial;        // as stored
        for (const QJsonValue &v : c.db.rows(QStringLiteral("SELECT drone_id, serial_no, uin, model_code, customer_id, sale_invoice_date, warranty_years, warranty_expiry FROM drones"))) {
            droneBySerial.insert(v.toObject().value(QLatin1String("serialNo")).toString().toUpper(), v.toObject());
            serials.insert(v.toObject().value(QLatin1String("serialNo")).toString().toUpper());
            if (!v.toObject().value(QLatin1String("uin")).toString().isEmpty())
                uins.insert(v.toObject().value(QLatin1String("uin")).toString().toUpper());
        }
        QSet<QString> inFile;
        for (int r = 1; r < details->rows.size(); ++r) {
            const QStringList &row = details->rows.at(r);
            const QString serial = at(row, "serial number"), customer = at(row, "customer name"), model = at(row, "model");
            QString uin = at(row, "uin");
            if (serial.isEmpty() && customer.isEmpty() && uin.isEmpty())
                continue;
            ++drones.found;
            if (serial.isEmpty()) { drones.skip(r + 1, uin, QStringLiteral("no serial number")); continue; }
            if (inFile.contains(serial.toUpper())) { drones.skip(r + 1, serial, QStringLiteral("this serial number is in the file twice; the first row is used")); continue; }
            inFile.insert(serial.toUpper());
            if (model.isEmpty()) { drones.skip(r + 1, serial, QStringLiteral("no model")); continue; }
            if (customer.isEmpty()) { drones.skip(r + 1, serial, QStringLiteral("no customer name")); continue; }
            // the customer of the row is created even when the drone itself is already known
            if (!customerByName.contains(key(customer))) {
                ++customers.added;
                qint64 id = 0;
                if (load) {
                    id = c.db.scalar(QStringLiteral("SELECT nextval(pg_get_serial_sequence('crm.customers', 'customer_id'))")).toLongLong();
                    c.db.exec(QStringLiteral("INSERT INTO customers (customer_id, customer_code, customer_type, name) VALUES (?, ?, ?::crm.customer_type, ?)"),
                              {id, QStringLiteral("CUST-%1").arg(id, 4, 10, QLatin1Char('0')), customerType(at(row, "customer")), customer});
                }
                customerByName.insert(key(customer), id);
                customerTypeByName.insert(key(customer), customerType(at(row, "customer")));
            }
            // a newer file may say another kind of customer; applied only for a row that is used
            const bool freshCustomer = customerTypeByName.value(key(customer)) == customerType(at(row, "customer")) || at(row, "customer").isEmpty()
                                       || customerType(at(row, "customer")) == QLatin1String("OTHER");
            auto applyCustomerKind = [&] {
                if (freshCustomer)
                    return;
                ++customers.changed;
                customerTypeByName.insert(key(customer), customerType(at(row, "customer")));
                if (load)
                    c.db.exec(QStringLiteral("UPDATE customers SET customer_type = ?::crm.customer_type WHERE customer_id = ?"), {customerType(at(row, "customer")), customerByName.value(key(customer))});
            };
            if (serials.contains(serial.toUpper())) {
                // already in the CRM: a newer file updates model, customer, invoice date and warranty where it says something else
                applyCustomerKind();
                const QJsonObject old = droneBySerial.value(serial.toUpper());
                const QDate newInvoice = date(at(row, "invoice date")), newExpiry = date(at(row, "warranty expiry"));
                bool yOk = false;
                const double newYears = at(row, "warranty years").toDouble(&yOk);
                const qint64 newCustomer = customerByName.value(key(customer));
                const bool differs = old.value(QLatin1String("modelCode")).toString() != model
                    || (load ? old.value(QLatin1String("customerId")).toInteger() != newCustomer : (newCustomer == 0 || old.value(QLatin1String("customerId")).toInteger() != newCustomer))
                    || (newInvoice.isValid() && old.value(QLatin1String("saleInvoiceDate")).toString().left(10) != newInvoice.toString(Qt::ISODate))
                    || (newExpiry.isValid() && old.value(QLatin1String("warrantyExpiry")).toString().left(10) != newExpiry.toString(Qt::ISODate))
                    || (yOk && newYears > 0 && newYears <= 20 && old.value(QLatin1String("warrantyYears")).toVariant().toDouble() != newYears);
                if (!differs) { ++drones.known; continue; }
                ++drones.changed;
                if (!modelCodes.contains(model))
                    addModel(model, QString(), QStringLiteral("Agri"));
                if (load)
                    c.db.exec(QStringLiteral("UPDATE drones SET model_code = ?, customer_id = ?, sale_invoice_date = coalesce(?, sale_invoice_date),"
                                             " warranty_expiry = coalesce(?, warranty_expiry), warranty_years = coalesce(?, warranty_years) WHERE drone_id = ?"),
                              {model, newCustomer, newInvoice.isValid() ? QVariant(newInvoice) : QVariant(), newExpiry.isValid() ? QVariant(newExpiry) : QVariant(),
                               (yOk && newYears > 0 && newYears <= 20) ? QVariant(newYears) : QVariant(), old.value(QLatin1String("droneId")).toInteger()});
                continue;
            }
            if (uin.compare(serial, Qt::CaseInsensitive) == 0)
                uin.clear();                             // the sheet repeats the serial where the UIN is not known
            if (!uin.isEmpty() && uins.contains(uin.toUpper())) { drones.skip(r + 1, serial, QStringLiteral("UIN %1 is already used by another drone").arg(uin)); continue; }
            const QDate invoice = date(at(row, "invoice date")), expiry = date(at(row, "warranty expiry"));
            if (!at(row, "invoice date").isEmpty() && !invoice.isValid()) { drones.skip(r + 1, serial, QStringLiteral("the invoice date cannot be read")); continue; }
            applyCustomerKind();
            bool yearsOk = false;
            double years = at(row, "warranty years").toDouble(&yearsOk);
            if (!yearsOk || years <= 0 || years > 20)
                years = 1;
            if (!modelCodes.contains(model))
                addModel(model, QString(), QStringLiteral("Agri"));   // a model that is in no "Model Types" sheet yet
            ++drones.added;
            serials.insert(serial.toUpper());
            if (!uin.isEmpty())
                uins.insert(uin.toUpper());
            if (load)
                c.db.exec(QStringLiteral("INSERT INTO drones (uin, serial_no, model_code, customer_id, sale_invoice_date, warranty_years, warranty_expiry)"
                                         " VALUES (?, ?, ?, ?, ?, ?, ?)"),
                          {uin.isEmpty() ? QVariant() : QVariant(uin), serial, model, customerByName.value(key(customer)),
                           invoice.isValid() ? QVariant(invoice) : QVariant(), years, expiry.isValid() ? QVariant(expiry) : QVariant()});
        }
        customers.found = customers.added;   // customers come from the drone rows; only new ones are counted
        customers.known = customersBefore;
    }

    // ---- engineers (columns by position, as in the sheet: name, code, -, SP name, type, -, licence, RPC, -, OEM training, joining date)
    if (engineers) {
        QSet<QString> knownCodes;
        for (const QJsonValue &v : c.db.rows(QStringLiteral("SELECT engineer_code FROM engineers")))
            knownCodes.insert(v.toObject().value(QLatin1String("engineerCode")).toString());
        for (int r = 1; r < engineers->rows.size(); ++r) {
            const QStringList &row = engineers->rows.at(r);
            const QString name = cell(row, 0), engineerCode = code(cell(row, 1));
            if (name.isEmpty() && engineerCode.isEmpty())
                continue;
            ++engineerPart.found;
            if (name.isEmpty() || engineerCode.isEmpty()) { engineerPart.skip(r + 1, name + engineerCode, QStringLiteral("name or engineer code is missing")); continue; }
            if (knownCodes.contains(engineerCode)) { ++engineerPart.known; continue; }
            const QString type = cell(row, 4).toUpper();
            if (type != QLatin1String("DSC") && type != QLatin1String("ASC")) { engineerPart.skip(r + 1, name, QStringLiteral("engineer type must be DSC or ASC")); continue; }
            const QString spName = cell(row, 3);
            qint64 dealerId = 0;
            if (type == QLatin1String("ASC")) {
                if (!dealerByName.contains(key(spName))) { engineerPart.skip(r + 1, name, QStringLiteral("service partner '%1' is not known").arg(spName)); continue; }
                dealerId = dealerByName.value(key(spName));
            }
            QString licence = cell(row, 6);
            licence = licence.compare(QLatin1String("Small"), Qt::CaseInsensitive) == 0 ? QStringLiteral("Small")
                    : licence.compare(QLatin1String("Medium"), Qt::CaseInsensitive) == 0 ? QStringLiteral("Medium") : QString();
            QString rpc = cell(row, 7);
            if (rpc.startsWith(QLatin1String("XXX"), Qt::CaseInsensitive))
                rpc.clear();                              // a placeholder, not a certificate number
            const QString training = cell(row, 9).toLower();
            const QVariant trained = training.isEmpty() || training.contains(QLatin1Char('/')) ? QVariant()
                                   : QVariant(training.startsWith(QLatin1Char('y')) || training.startsWith(QLatin1String("complete")) || training.startsWith(QLatin1String("trained")));
            const QDate joined = date(cell(row, 10));
            knownCodes.insert(engineerCode);
            ++engineerPart.added;
            if (load)
                c.db.exec(QStringLiteral("INSERT INTO engineers (engineer_code, name, dealer_id, engineer_type, licence_category, rpc_no, oem_trained, date_of_joining)"
                                         " VALUES (?, ?, ?, ?, ?, ?, ?, ?)"),
                          {engineerCode, name, bindId(dealerId), type, licence.isEmpty() ? QVariant() : QVariant(licence), rpc.isEmpty() ? QVariant() : QVariant(rpc),
                           trained, joined.isValid() ? QVariant(joined) : QVariant()});
        }
    }

    QJsonObject out{{"loaded", load}, {"models", models.json()}, {"dealers", dealers.json()}, {"sapCodes", sapCodes.json()},
                    {"customers", customers.json()}, {"drones", drones.json()}, {"engineers", engineerPart.json()},
                    {"sheets", QJsonObject{{"Model Types", modelTypes != nullptr}, {"SP Name", sp != nullptr}, {"Model Details", details != nullptr}, {"Engineer Master", engineers != nullptr}}}};
    if (load) {
        c.audit(QStringLiteral("IMPORT"), QStringLiteral("masters"), QStringLiteral("basic-details"), {},
                QJsonObject{{"file", c.str("fileName")}, {"models", models.added}, {"dealers", dealers.added}, {"sapCodes", sapCodes.added},
                            {"customers", customers.added}, {"drones", drones.added}, {"engineers", engineerPart.added}});
        c.status = 201;
    }
    return out;
}
