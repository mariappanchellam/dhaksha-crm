#include "FirstBatch.h"
#include "ApiServer.h"
#include "MastersImport.h"
#include "PriceImport.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QJsonArray>

namespace {
// Runs one load as "the package": no person, but the rights the two loads ask for.
bool loadOne(Db &db, const QString &file, const QString &kind, QTextStream &out)
{
    QFile f(file);
    if (!f.exists())
        return true;                                   // this package brings no such workbook
    if (!f.open(QIODevice::ReadOnly)) {
        out << "Cannot read " << file << Qt::endl;
        return false;
    }
    const QByteArray content = f.readAll();
    const QString sum = QString::fromLatin1(QCryptographicHash::hash(content, QCryptographicHash::Sha256).toHex());
    try {
        db.begin();
        if (db.scalar(QStringLiteral("SELECT 1 FROM audit_logs WHERE action = 'FIRST_BATCH' AND entity_type = ? AND entity_id = ?"), {kind, sum}).isValid()) {
            db.commit();
            out << QFileInfo(file).fileName() << ": already loaded, nothing to do." << Qt::endl;
            return true;
        }
        AuthUser package;
        package.party = QStringLiteral("CHENNAI");
        package.permissions = {QStringLiteral("master.manage"), QStringLiteral("price.manage"), QStringLiteral("price.view_dealer")};
        Ctx c{db, package, QJsonObject{{"xlsx", QString::fromLatin1(content.toBase64())}, {"fileName", QFileInfo(file).fileName()}, {"load", true}}, {}, {}};
        if (kind == QLatin1String("masters")) {
            const QJsonObject r = importMasters(c);
            auto n = [&](const char *part, const char *key) { return r.value(QLatin1String(part)).toObject().value(QLatin1String(key)).toInt(); };
            out << QFileInfo(file).fileName() << ": " << n("dealers", "new") << " service partners, " << n("customers", "new") << " customers, "
                << n("drones", "new") << " drones, " << n("engineers", "new") << " engineers added; " << n("drones", "changed") + n("customers", "changed")
                << " updated; " << n("drones", "skipped") + n("engineers", "skipped") + n("sapCodes", "skipped") << " rows left out." << Qt::endl;
        } else {
            c.body.insert(QStringLiteral("name"), QStringLiteral("Price list of the package (%1)").arg(QDate::currentDate().toString(Qt::ISODate)));
            const QJsonObject r = importPriceList(c);
            const qint64 listId = r.value(QLatin1String("priceList")).toObject().value(QLatin1String("priceListId")).toInteger();
            // the package's list is the default: in force at once, recorded as approved by the package
            db.exec(QStringLiteral("UPDATE price_lists SET status = 'APPROVED', approved_at = now() WHERE price_list_id = ?"), {listId});
            c.audit(QStringLiteral("APPROVE"), QStringLiteral("price_list"), listId, {}, {}, QStringLiteral("Approved with the server package (first batch)"));
            out << QFileInfo(file).fileName() << ": " << r.value(QLatin1String("toLoad")).toInt() << " materials with prices loaded and in force; "
                << r.value(QLatin1String("skipped")).toInt() << " rows left out." << Qt::endl;
        }
        db.exec(QStringLiteral("INSERT INTO audit_logs (action, entity_type, entity_id, remarks) VALUES ('FIRST_BATCH', ?, ?, ?)"),
                {kind, sum, QStringLiteral("Loaded from the server package: %1").arg(QFileInfo(file).fileName())});
        db.commit();
        return true;
    } catch (const ApiError &e) {
        db.rollback();
        out << QFileInfo(file).fileName() << " was not loaded, nothing of it was kept: " << e.message << Qt::endl;
        return false;
    }
}
} // namespace

bool loadFirstBatch(Db &db, const QString &dir, QTextStream &out)
{
    const bool masters = loadOne(db, QDir(dir).filePath(QStringLiteral("basic-details.xlsx")), QStringLiteral("masters"), out);
    const bool prices = loadOne(db, QDir(dir).filePath(QStringLiteral("price-list.xlsx")), QStringLiteral("price_list"), out);
    return masters && prices;
}
