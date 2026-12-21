#include "InventoryImport.h"

#include "crypto.h"

#include <QFile>
#include <QHash>
#include <QSqlDatabase>
#include <QSqlError>
#include <QSqlQuery>

bool importInventoryUsers(Db &db, const QString &sqliteFile, const QString &mapFile, QTextStream &out)
{
    struct Target { QString party, code; QStringList roles; };
    QHash<QString, Target> map;
    QFile mf(mapFile);
    if (!mf.open(QIODevice::ReadOnly)) {
        out << "Cannot read the user map " << mapFile << Qt::endl;
        return false;
    }
    while (!mf.atEnd()) {
        const QStringList f = QString::fromUtf8(mf.readLine()).trimmed().split(QLatin1Char(','));
        if (f.size() < 4 || f.at(0).startsWith(QLatin1Char('#')) || f.at(0) == QLatin1String("username"))
            continue;
        map.insert(dcrypto::normalizeUsername(f.at(0)),
                   {f.at(1).trimmed().toUpper(), f.at(2).trimmed(), f.at(3).trimmed().split(QLatin1Char(';'), Qt::SkipEmptyParts)});
    }

    struct Old { QString username, fullName, email, phone, status; QByteArray publicKey; bool approved; };
    QList<Old> users;
    {
        QSqlDatabase src = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("inventory"));
        src.setDatabaseName(sqliteFile);
        src.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
        if (!src.open()) {
            out << "Cannot open " << sqliteFile << ": " << src.lastError().text() << Qt::endl;
            return false;
        }
        QSqlQuery q(src);
        if (!q.exec(QStringLiteral("SELECT username, full_name, email, phone, status, public_key, approved FROM users ORDER BY id"))) {
            out << "That file is not a Dhaksha_Inventory database: " << q.lastError().text() << Qt::endl;
            return false;
        }
        while (q.next())
            users.append({q.value(0).toString(), q.value(1).toString(), q.value(2).toString(), q.value(3).toString(),
                          q.value(4).toString(), q.value(5).toByteArray(), q.value(6).toInt() != 0});
        src.close();
    }
    QSqlDatabase::removeDatabase(QStringLiteral("inventory"));

    int imported = 0, skipped = 0;
    try {
        db.begin();
        db.setSystemContext();
        for (const Old &u : users) {
            const QString login = dcrypto::normalizeUsername(u.username);
            if (!map.contains(login)) {
                out << "  skipped " << login << ": not in the user map" << Qt::endl;
                ++skipped;
                continue;
            }
            if (db.scalar(QStringLiteral("SELECT 1 FROM users WHERE login = ?"), {login}).isValid()
                || db.scalar(QStringLiteral("SELECT 1 FROM user_keys WHERE public_key = ?"), {u.publicKey}).isValid()) {
                out << "  skipped " << login << ": already in the CRM" << Qt::endl;
                ++skipped;
                continue;
            }
            const Target t = map.value(login);
            QVariant dealerId, customerId;
            if (t.party == QLatin1String("DEALER"))
                dealerId = db.scalar(QStringLiteral("SELECT dealer_id FROM dealers WHERE dealer_code = ?"), {t.code});
            else if (t.party == QLatin1String("CUSTOMER"))
                customerId = db.scalar(QStringLiteral("SELECT customer_id FROM customers WHERE customer_code = ?"), {t.code});
            if ((t.party == QLatin1String("DEALER") && dealerId.isNull()) || (t.party == QLatin1String("CUSTOMER") && customerId.isNull())
                || (t.party != QLatin1String("DEALER") && t.party != QLatin1String("CUSTOMER") && t.party != QLatin1String("CHENNAI"))) {
                out << "  skipped " << login << ": party or code in the user map is not known (" << t.party << " " << t.code << ")" << Qt::endl;
                ++skipped;
                continue;
            }
            bool rolesFit = !t.roles.isEmpty();
            for (const QString &role : t.roles)
                rolesFit = rolesFit && db.scalar(QStringLiteral("SELECT scope::text FROM roles WHERE role_code = ?"), {role}).toString() == t.party;
            if (!rolesFit) {
                out << "  skipped " << login << ": a role in the user map does not exist or does not fit " << t.party << Qt::endl;
                ++skipped;
                continue;
            }
            // Blocked stays blocked; an account that was still waiting for approval keeps waiting.
            const QString status = u.status == QLatin1String("blocked") ? QStringLiteral("BLOCKED")
                                   : u.approved ? QStringLiteral("ACTIVE") : QStringLiteral("PENDING_APPROVAL");
            const qint64 id = db.scalar(QStringLiteral(
                "INSERT INTO users (login, full_name, email, mobile, party, dealer_id, customer_id, status)"
                " VALUES (?,?,?,?,?::party_kind,?,?,?) RETURNING user_id"),
                {login, u.fullName, u.email.isEmpty() ? QVariant() : QVariant(u.email), u.phone.isEmpty() ? QVariant() : QVariant(u.phone),
                 t.party, dealerId, customerId, status}).toLongLong();
            db.exec(QStringLiteral("INSERT INTO user_keys (user_id, public_key, fingerprint, key_origin, device_label, approved_at)"
                                   " VALUES (?,?,?,'PASSWORD_DERIVED_LEGACY','carried over from Dhaksha_Inventory', CASE WHEN ?::boolean THEN now() END)"),
                    {id, u.publicKey, dcrypto::fingerprint(u.publicKey), u.approved});
            for (const QString &role : t.roles)
                db.exec(QStringLiteral("INSERT INTO user_roles (user_id, role_code) VALUES (?, ?)"), {id, role});
            db.exec(QStringLiteral("INSERT INTO audit_logs (action, entity_type, entity_id, remarks) VALUES ('IMPORT_INVENTORY_USER', 'user', ?, ?)"),
                    {QString::number(id), QStringLiteral("Carried over from Dhaksha_Inventory; key %1").arg(dcrypto::fingerprint(u.publicKey))});
            out << "  imported " << login << " as " << t.party << " " << t.roles.join(QLatin1Char(';')) << " (" << status << ")" << Qt::endl;
            ++imported;
        }
        db.commit();
    } catch (const ApiError &e) {
        db.rollback();
        out << "Import failed, nothing was changed: " << e.message << Qt::endl;
        return false;
    }
    out << "Inventory users: " << imported << " imported, " << skipped << " skipped" << Qt::endl;
    return true;
}

bool importInventoryImages(Db &db, const QString &sqliteFile, bool replace, QTextStream &out)
{
    struct Picture { QString partNo, mime; QByteArray image; };
    QList<Picture> pictures;
    {
        QSqlDatabase src = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("inventory-images"));
        src.setDatabaseName(sqliteFile);
        src.setConnectOptions(QStringLiteral("QSQLITE_OPEN_READONLY"));
        if (!src.open()) {
            out << "Cannot open " << sqliteFile << ": " << src.lastError().text() << Qt::endl;
            return false;
        }
        QSqlQuery q(src);
        if (!q.exec(QStringLiteral("SELECT part_no, image, image_mime FROM parts WHERE image IS NOT NULL"))) {
            out << "That file is not a Dhaksha_Inventory database: " << q.lastError().text() << Qt::endl;
            return false;
        }
        while (q.next())
            pictures << Picture{q.value(0).toString().trimmed(), q.value(2).toString(), q.value(1).toByteArray()};
    }
    QSqlDatabase::removeDatabase(QStringLiteral("inventory-images"));
    out << "Dhaksha_Inventory holds " << pictures.size() << " uploaded part pictures." << Qt::endl;
    int copied = 0, kept = 0, unknown = 0, unusable = 0;
    try {
        db.begin();
        for (const Picture &p : std::as_const(pictures)) {
            const QString mime = p.image.startsWith("\xFF\xD8\xFF") ? QStringLiteral("image/jpeg")
                               : p.image.startsWith("\x89PNG\r\n\x1A\n") ? QStringLiteral("image/png") : QString();
            if (mime.isEmpty() || p.image.size() > 8 * 1024 * 1024) { ++unusable; continue; }
            const QVariant id = db.scalar(QStringLiteral("SELECT component_id FROM components WHERE material_code = ?"), {p.partNo});
            if (!id.isValid() || id.isNull()) { ++unknown; continue; }
            if (!replace && db.scalar(QStringLiteral("SELECT 1 FROM component_images WHERE component_id = ?"), {id}).isValid()) { ++kept; continue; }
            db.exec(QStringLiteral("INSERT INTO component_images (component_id, image, mime) VALUES (?, ?, ?)"
                                   " ON CONFLICT (component_id) DO UPDATE SET image = EXCLUDED.image, mime = EXCLUDED.mime, updated_at = now()"), {id, p.image, mime});
            ++copied;
        }
        if (copied > 0)
            db.exec(QStringLiteral("INSERT INTO audit_logs (action, entity_type, entity_id, remarks) VALUES ('IMPORT_INVENTORY_IMAGES', 'component_image', 'inventory', ?)"),
                    {QStringLiteral("%1 part pictures copied from Dhaksha_Inventory").arg(copied)});
        db.commit();
    } catch (const ApiError &e) {
        db.rollback();
        out << "Copy failed, nothing was changed: " << e.message << Qt::endl;
        return false;
    }
    out << copied << " pictures copied to the CRM materials";
    if (kept) out << ", " << kept << " materials kept the picture they already had";
    if (unknown) out << ", " << unknown << " belong to part numbers that are not CRM materials (load the price list first)";
    if (unusable) out << ", " << unusable << " are not JPEG or PNG";
    out << "." << Qt::endl;
    return true;
}
