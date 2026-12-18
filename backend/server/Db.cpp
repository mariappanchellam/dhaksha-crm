#include "Db.h"

#include <QDate>
#include <QJsonDocument>
#include <QSqlError>
#include <QTimeZone>

namespace {

// Turns a PostgreSQL error into an HTTP status and a message that is safe to show.
ApiError translate(const QSqlError &e, const QString &sql)
{
    const QString state = e.nativeErrorCode();
    QString text = e.databaseText().section(QLatin1Char('\n'), 0, 0);
    text.remove(QStringLiteral("ERROR:  "));
    if (state == QLatin1String("P0001")) // RAISE EXCEPTION in a schema trigger (append-only, locked revision ...)
        return {409, text};
    if (state == QLatin1String("23505"))
        return {409, QStringLiteral("That record already exists.")};
    if (state == QLatin1String("23514"))
        return {409, QStringLiteral("Not allowed: not enough stock, or a value is outside its allowed range.")};
    if (state == QLatin1String("23503"))
        return {400, QStringLiteral("The request refers to a record that does not exist.")};
    if (state == QLatin1String("23502"))
        return {400, QStringLiteral("A required value is missing.")};
    if (state.startsWith(QLatin1String("22")))
        return {400, QStringLiteral("A value in the request is not valid (number, date or option).")};
    if (state == QLatin1String("42501"))
        return {403, QStringLiteral("You are not allowed to do this.")};
    qWarning().noquote() << "SQL error" << state << e.databaseText() << "\n  in:" << sql;
    return {500, QStringLiteral("The server could not complete the request.")};
}

QString camel(const QString &snake)
{
    QString out;
    out.reserve(snake.size());
    bool upper = false;
    for (const QChar c : snake) {
        if (c == QLatin1Char('_')) {
            upper = true;
        } else {
            out += upper ? c.toUpper() : c;
            upper = false;
        }
    }
    return out;
}

} // namespace

QJsonValue toCamel(const QJsonValue &value)
{
    if (value.isArray()) {
        QJsonArray out;
        for (const QJsonValue &v : value.toArray())
            out.append(toCamel(v));
        return out;
    }
    if (value.isObject()) {
        QJsonObject out;
        const QJsonObject in = value.toObject();
        for (auto it = in.begin(); it != in.end(); ++it)
            out.insert(camel(it.key()), toCamel(it.value()));
        return out;
    }
    return value;
}

QVariant jsonBind(const QJsonValue &value)
{
    switch (value.type()) {
    case QJsonValue::String: {
        const QString s = value.toString().trimmed();
        return s.isEmpty() ? QVariant() : QVariant(s);
    }
    case QJsonValue::Double: {
        const double d = value.toDouble();
        if (d == double(qint64(d)))
            return QString::number(qint64(d)); // ids and whole numbers must stay castable to bigint
        return QString::number(d, 'f', 6);
    }
    case QJsonValue::Bool:
        return value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
    default:
        return QVariant();
    }
}

bool Db::open(const DbOptions &options, QString *error)
{
    m_options = options;
    if (!QSqlDatabase::contains(QStringLiteral("crm")))
        m_db = QSqlDatabase::addDatabase(QStringLiteral("QPSQL"), QStringLiteral("crm"));
    m_db.setHostName(options.host);
    m_db.setPort(options.port);
    m_db.setDatabaseName(options.database);
    m_db.setUserName(options.user);
    m_db.setPassword(options.password);
    QString connect = QStringLiteral("connect_timeout=8;application_name=dhaksha-crm");
    if (!options.sslMode.isEmpty())
        connect += QStringLiteral(";sslmode=") + options.sslMode;
    m_db.setConnectOptions(connect);
    if (!m_db.open()) {
        *error = m_db.lastError().text();
        return false;
    }
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral("SET search_path = crm, public")) || !q.exec(QStringLiteral("SET TIME ZONE 'Asia/Kolkata'"))) {
        *error = q.lastError().text();
        return false;
    }
    m_inTx = false;
    return true;
}

bool Db::checkRole(QString *error)
{
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral(
            "SELECT (SELECT rolsuper OR rolbypassrls FROM pg_roles WHERE rolname = current_user),"
            " EXISTS (SELECT 1 FROM pg_tables WHERE schemaname = 'crm' AND tableowner = current_user),"
            " EXISTS (SELECT 1 FROM pg_tables WHERE schemaname = 'crm' AND tablename = 'crash_invoices')"))
        || !q.next()) {
        *error = q.lastError().text();
        return false;
    }
    if (!q.value(2).toBool()) {
        *error = QStringLiteral("The database has no crm schema. Load database/schema.sql, seed_roles.sql and api_role.sql first.");
        return false;
    }
    if (q.value(0).toBool() || q.value(1).toBool()) {
        *error = QStringLiteral("Database user '%1' is a superuser or owns the crm tables, so PostgreSQL would skip "
                                "row-level security and dealers could see each other's data. Connect as the API "
                                "role set up by database/api_role.sql.").arg(m_options.user);
        return false;
    }
    return true;
}

void Db::begin()
{
    if (m_inTx)
        rollback();
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral("BEGIN"))) {
        // The connection may have dropped (database restart, idle timeout): reconnect once.
        m_db.close();
        QString error;
        if (!open(m_options, &error) || !q.exec(QStringLiteral("BEGIN"))) {
            qWarning().noquote() << "Database unavailable:" << error << q.lastError().text();
            throw ApiError{503, QStringLiteral("The database is not reachable. Try again shortly.")};
        }
    }
    m_inTx = true;
}

void Db::setContext(const AuthUser &user)
{
    exec(QStringLiteral("SELECT set_config('app.party', ?, true), set_config('app.dealer_id', ?, true),"
                        " set_config('app.customer_id', ?, true)"),
         {user.party, user.dealerId ? QString::number(user.dealerId) : QString(),
          user.customerId ? QString::number(user.customerId) : QString()});
}

void Db::setSystemContext()
{
    exec(QStringLiteral("SELECT set_config('app.party', 'CHENNAI', true)"));
}

void Db::commit()
{
    if (!m_inTx)
        return;
    m_inTx = false;
    QSqlQuery q(m_db);
    if (!q.exec(QStringLiteral("COMMIT")))
        throw translate(q.lastError(), QStringLiteral("COMMIT"));
}

void Db::rollback()
{
    if (!m_inTx)
        return;
    m_inTx = false;
    QSqlQuery q(m_db);
    q.exec(QStringLiteral("ROLLBACK"));
}

QSqlQuery Db::exec(const QString &sql, const QVariantList &binds)
{
    QSqlQuery q(m_db);
    bool ok = q.prepare(sql);
    if (ok) {
        for (const QVariant &b : binds)
            q.addBindValue(b);
        ok = q.exec();
    }
    if (!ok) {
        // PostgreSQL has aborted the transaction. Roll back now, while the statement still
        // exists, so the driver can release it cleanly; the request is answered with the error.
        const ApiError error = translate(q.lastError(), sql);
        rollback();
        throw error;
    }
    return q;
}

QJsonArray Db::rows(const QString &sql, const QVariantList &binds)
{
    // PostgreSQL builds the JSON, so numbers, dates and nulls keep their exact form.
    QSqlQuery q = exec(QStringLiteral("WITH t AS (") + sql
                           + QStringLiteral(") SELECT coalesce(json_agg(row_to_json(t)), '[]')::text FROM t"),
                       binds);
    if (!q.next())
        return {};
    return toCamel(QJsonDocument::fromJson(q.value(0).toString().toUtf8()).array()).toArray();
}

QJsonObject Db::row(const QString &sql, const QVariantList &binds)
{
    const QJsonArray all = rows(sql, binds);
    return all.isEmpty() ? QJsonObject() : all.first().toObject();
}

QVariant Db::scalar(const QString &sql, const QVariantList &binds)
{
    QSqlQuery q = exec(sql, binds);
    return q.next() ? q.value(0) : QVariant();
}

QString Db::nextDocNo(const QString &prefix)
{
    // Numbering year follows the Indian calendar date, not UTC.
    return scalar(QStringLiteral("SELECT next_doc_no(?, extract(year FROM now() AT TIME ZONE 'Asia/Kolkata')::int)"),
                  {prefix}).toString();
}

QJsonObject insertRow(Db &db, const QString &table, const QList<Col> &cols, const QJsonObject &body,
                      const QList<QPair<QString, QVariant>> &fixed)
{
    QStringList names, holders;
    QVariantList binds;
    for (const Col &c : cols) {
        if (!body.contains(QLatin1String(c.json)))
            continue;
        names << QLatin1String(c.col);
        holders << QStringLiteral("?::") + QLatin1String(c.cast);
        binds << jsonBind(body.value(QLatin1String(c.json)));
    }
    for (const auto &f : fixed) {
        names << f.first.section(QStringLiteral("::"), 0, 0);
        holders << (f.first.contains(QStringLiteral("::")) ? QStringLiteral("?::") + f.first.section(QStringLiteral("::"), 1)
                                                           : QStringLiteral("?"));
        binds << f.second;
    }
    return db.row(QStringLiteral("INSERT INTO %1 (%2) VALUES (%3) RETURNING *")
                      .arg(table, names.join(QLatin1Char(',')), holders.join(QLatin1Char(','))),
                  binds);
}

QJsonObject updateRow(Db &db, const QString &table, const QString &keyCol, qint64 id, const QList<Col> &cols,
                      const QJsonObject &body)
{
    QStringList sets;
    QVariantList binds;
    for (const Col &c : cols) {
        if (!body.contains(QLatin1String(c.json)))
            continue;
        sets << QStringLiteral("%1 = ?::%2").arg(QLatin1String(c.col), QLatin1String(c.cast));
        binds << jsonBind(body.value(QLatin1String(c.json)));
    }
    if (sets.isEmpty())
        return db.row(QStringLiteral("SELECT * FROM %1 WHERE %2 = ?").arg(table, keyCol), {id});
    binds << id;
    return db.row(QStringLiteral("UPDATE %1 SET %2 WHERE %3 = ? RETURNING *").arg(table, sets.join(QLatin1Char(',')), keyCol),
                  binds);
}
