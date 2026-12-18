// PostgreSQL access for the Dhaksha CRM server (QtSql, QPSQL driver).
//
// One connection, one transaction per HTTP request. At the start of each
// transaction the signed-in user's party, dealer and customer are handed to
// PostgreSQL (SET LOCAL app.party ...), so the row-level security policies in
// database/schema.sql decide which rows that request can see or change.
#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QSet>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QString>
#include <QVariantList>

// Thrown by handlers and by the database layer; turned into an HTTP error reply.
struct ApiError {
    int status;
    QString message;
};

struct AuthUser {
    qint64 id = 0;
    QString login;
    QString fullName;
    QString party;        // CHENNAI | DEALER | CUSTOMER
    qint64 dealerId = 0;  // set for party DEALER
    qint64 customerId = 0; // set for party CUSTOMER
    qint64 keyId = 0;     // key that opened this session
    QSet<QString> roles;
    QSet<QString> permissions;

    bool can(const QString &permission) const { return permissions.contains(permission); }
    bool isChennai() const { return party == QLatin1String("CHENNAI"); }
    bool isDealer() const { return party == QLatin1String("DEALER"); }
    bool isCustomer() const { return party == QLatin1String("CUSTOMER"); }
};

struct DbOptions {
    QString host = QStringLiteral("127.0.0.1");
    int port = 5432;
    QString database = QStringLiteral("crm");
    QString user = QStringLiteral("crm_api");
    QString password;      // from the environment or a file at run time, never from the repository
    QString sslMode;       // e.g. "require" for Amazon RDS
};

class Db
{
public:
    bool open(const DbOptions &options, QString *error);
    // Refuses a role that PostgreSQL would exempt from row-level security.
    bool checkRole(QString *error);

    void begin();                          // starts a transaction with no user (sees no dealer data)
    void setContext(const AuthUser &user); // SET LOCAL app.party / app.dealer_id / app.customer_id
    void setSystemContext();               // background jobs: acts as Chennai
    void commit();
    void rollback();

    // All of these throw ApiError when PostgreSQL reports an error.
    QSqlQuery exec(const QString &sql, const QVariantList &binds = {});
    QJsonArray rows(const QString &sql, const QVariantList &binds = {}); // keys in camelCase
    QJsonObject row(const QString &sql, const QVariantList &binds = {}); // first row, or empty
    QVariant scalar(const QString &sql, const QVariantList &binds = {});
    QString nextDocNo(const QString &prefix);                            // DHK-CR-2026-00001

private:
    DbOptions m_options;
    QSqlDatabase m_db;
    bool m_inTx = false;
};

// JSON helpers shared by the route files.
QVariant jsonBind(const QJsonValue &value);            // JSON value -> bind value (empty string = NULL)
QJsonValue toCamel(const QJsonValue &value);           // snake_case keys -> camelCase, recursively

struct Col {
    const char *json;  // key in the request body
    const char *col;   // column name
    const char *cast;  // PostgreSQL type the text is cast to
};
// INSERT of the whitelisted columns present in body, plus fixed values. Returns the new row.
QJsonObject insertRow(Db &db, const QString &table, const QList<Col> &cols, const QJsonObject &body,
                      const QList<QPair<QString, QVariant>> &fixed = {});
// UPDATE of the whitelisted columns present in body. Returns the row, or empty when not found.
QJsonObject updateRow(Db &db, const QString &table, const QString &keyCol, qint64 id, const QList<Col> &cols,
                      const QJsonObject &body);
