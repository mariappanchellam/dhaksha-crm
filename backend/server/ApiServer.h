// REST API of the Dhaksha CRM server (QtHttpServer), grown from the Dhaksha_Inventory server.
// The contract is backend/openapi.yaml.
#pragma once

#include "Db.h"

#include <QHash>
#include <QHttpServer>
#include <QHttpServerResponse>
#include <QObject>
#include <QUrlQuery>

#include <functional>

struct ServerOptions {
    quint16 port = 8080;
    QString address = QStringLiteral("0.0.0.0");
    QString webRoot;       // optional folder with a web client
    QString certFile;      // optional TLS certificate (PEM)
    QString keyFile;       // optional TLS private key (PEM)
    QString allowedOrigin = QStringLiteral("*");
    int authAttemptsPerMinute = 30; // sign-in / sign-up attempts allowed per address per minute
    QString setupCode;     // one-time code for creating the first super admin; held in memory only
};

// Everything a handler needs for one request. Lives inside one database transaction.
struct Ctx {
    Db &db;
    AuthUser user;
    QJsonObject body;
    QUrlQuery query;
    QString ip;
    int status = 200;

    void need(const char *permission) const;                       // throws 403
    void needAny(std::initializer_list<const char *> permissions) const;
    bool can(const char *permission) const { return user.can(QLatin1String(permission)); }
    QString str(const char *key) const { return body.value(QLatin1String(key)).toString().trimmed(); }
    qint64 num(const char *key) const { return body.value(QLatin1String(key)).toInteger(); }
    QString q(const char *key) const { return query.queryItemValue(QLatin1String(key), QUrl::FullyDecoded).trimmed(); }
    void audit(const QString &action, const QString &entityType, const QVariant &entityId, const QJsonObject &oldValue = {},
               const QJsonObject &newValue = {}, const QString &remarks = {}, qint64 crashId = 0, qint64 invoiceId = 0);
};

using Handler = std::function<QJsonObject(Ctx &)>;

class ApiServer : public QObject
{
    Q_OBJECT
public:
    ApiServer(Db *db, const ServerOptions &options, QObject *parent = nullptr);
    bool start(QString *error);
    void runSlaJob(); // escalations and breach alerts; also called by a timer

private:
    struct Challenge {
        QString login;
        QByteArray nonce;
        qint64 expiresAt = 0;
    };

    // Runs fn inside a transaction. With auth, the caller must hold a valid session and the
    // transaction carries the caller's dealer / customer scope for row-level security.
    QHttpServerResponse call(const QHttpServerRequest &request, bool auth, const Handler &fn);
    QHttpServerResponse api(const QHttpServerRequest &request, const Handler &fn) { return call(request, true, fn); }
    QHttpServerResponse open(const QHttpServerRequest &request, const Handler &fn) { return call(request, false, fn); }
    bool authenticate(const QHttpServerRequest &request, AuthUser *user);
    void rateLimit(const QString &ip);
    void serveStatic(const QHttpServerRequest &request, QHttpServerResponder &responder);

    void registerAuthRoutes();
    void registerMasterRoutes();
    void registerCrashRoutes();
    void registerInventoryRoutes();
    void registerInvoiceRoutes();
    void registerPartsInvoiceRoutes();

    // shared by route files
    QJsonObject crashDetail(Ctx &c, qint64 crashId);
    QJsonObject invoiceDetail(Ctx &c, qint64 invoiceId);
    void changeCrashStatus(Ctx &c, const QJsonObject &crash, const QString &to, const QString &remarks);
    // One row in the append-only stock ledger plus the matching change of the balance row.
    // refs: crash_id, invoice_id, parts_request_id, transfer_id, reservation_id.
    void postStock(Ctx &c, const QString &type, qint64 warehouseId, qint64 componentId, const QString &ownership,
                   const QString &bucket, double qty, const QVariantMap &refs = {}, const QString &remarks = {},
                   const QString &clientRef = {});
    QJsonObject warehouseFor(Ctx &c, qint64 warehouseId); // throws unless the caller may post stock there
    void settleInvoice(Ctx &c, qint64 invoiceId);
    QString slaBand(int ageDays) const;
    void loadSlaPolicy();

    Db *m_db;
    ServerOptions m_options;
    QHttpServer m_http;
    QHash<QString, Challenge> m_challenges;       // challengeId -> challenge (one-time use)
    QHash<QString, QList<qint64>> m_authAttempts; // ip -> timestamps
    QJsonArray m_slaBands;                        // from sla_policies
    QJsonArray m_slaEscalations;
    int m_slaTargetDays = 15;
};

// small helpers used across route files
QVariant bindId(qint64 id);                                  // 0 -> NULL
[[noreturn]] void fail(int status, const QString &message);
QJsonObject found(const QJsonObject &row, const QString &what); // throws 404 when empty
// In-app notification to every active user holding a role (dealerId 0 = any dealer / Chennai).
void notifyRole(Db &db, const QString &role, qint64 dealerId, const QString &eventType, const QString &dedupePrefix,
                qint64 crashId, qint64 invoiceId, const QString &title, const QString &body);
