#include "ApiServer.h"

#include "crypto.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHttpHeaders>
#include <QHttpServerRequest>
#include <QHttpServerResponder>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QSslConfiguration>
#include <chrono>
#include <QHttpServerConfiguration>
#include <QSslKey>
#include <QSslServer>
#include <QTcpServer>
#include <QTimer>

using Status = QHttpServerResponse::StatusCode;
using Method = QHttpServerRequest::Method;

namespace {
constexpr int kSessionHours = 12;
constexpr int kChallengeTtlSeconds = 90;
constexpr int kMaxBodyBytes = 4 * 1024 * 1024;
constexpr int kMaxPendingKeys = 3;

QByteArray mimeFor(const QString &path)
{
    static const QHash<QString, QByteArray> kTypes{
        {"html", "text/html; charset=utf-8"}, {"js", "text/javascript"},      {"wasm", "application/wasm"},
        {"css", "text/css"},                  {"svg", "image/svg+xml"},       {"png", "image/png"},
        {"jpg", "image/jpeg"},                {"ico", "image/x-icon"},        {"json", "application/json"},
        {"txt", "text/plain; charset=utf-8"}, {"yaml", "text/yaml; charset=utf-8"},
    };
    return kTypes.value(QFileInfo(path).suffix().toLower(), "application/octet-stream");
}

QJsonObject userJson(const AuthUser &u)
{
    QStringList roles(u.roles.begin(), u.roles.end()), permissions(u.permissions.begin(), u.permissions.end());
    roles.sort();
    permissions.sort();
    return {{"id", u.id}, {"login", u.login}, {"fullName", u.fullName}, {"party", u.party},
            {"dealerId", u.dealerId ? QJsonValue(u.dealerId) : QJsonValue()},
            {"customerId", u.customerId ? QJsonValue(u.customerId) : QJsonValue()},
            {"roles", QJsonArray::fromStringList(roles)}, {"permissions", QJsonArray::fromStringList(permissions)}};
}
} // namespace

QVariant bindId(qint64 id)
{
    return id ? QVariant(id) : QVariant();
}

void fail(int status, const QString &message)
{
    throw ApiError{status, message};
}

QJsonObject found(const QJsonObject &row, const QString &what)
{
    if (row.isEmpty())
        fail(404, what + QStringLiteral(" not found."));
    return row;
}

void Ctx::need(const char *permission) const
{
    if (!can(permission))
        fail(403, QStringLiteral("Your role does not allow this."));
}

void Ctx::needAny(std::initializer_list<const char *> permissions) const
{
    for (const char *p : permissions)
        if (can(p))
            return;
    fail(403, QStringLiteral("Your role does not allow this."));
}

void Ctx::audit(const QString &action, const QString &entityType, const QVariant &entityId, const QJsonObject &oldValue,
                const QJsonObject &newValue, const QString &remarks, qint64 crashId, qint64 invoiceId)
{
    auto doc = [](const QJsonObject &o) {
        return o.isEmpty() ? QVariant() : QVariant(QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)));
    };
    db.exec(QStringLiteral("INSERT INTO audit_logs (actor_id, action, entity_type, entity_id, crash_id, invoice_id,"
                           " old_value, new_value, remarks, ip) VALUES (?,?,?,?,?,?,?::jsonb,?::jsonb,?,?::inet)"),
            {bindId(user.id), action, entityType, entityId.toString(), bindId(crashId), bindId(invoiceId), doc(oldValue),
             doc(newValue), remarks.isEmpty() ? QVariant() : QVariant(remarks), ip.isEmpty() ? QVariant() : QVariant(ip)});
}

ApiServer::ApiServer(Db *db, const ServerOptions &options, QObject *parent)
    : QObject(parent), m_db(db), m_options(options)
{
    // A connection that is still receiving a large answer must not be closed as "idle": over a slow
    // line the browser version (about 11 MB) takes minutes, and the default of a few seconds cut it off.
    QHttpServerConfiguration configuration = m_http.configuration();
    configuration.setKeepAliveTimeout(std::chrono::minutes(30));
    m_http.setConfiguration(configuration);
    m_http.route("/api/health", Method::Get, [] { return QHttpServerResponse(QJsonObject{{"ok", true}, {"service", "dhaksha-crm"}}); });
    registerAuthRoutes();
    registerMasterRoutes();
    registerCrashRoutes();
    registerInventoryRoutes();
    registerInvoiceRoutes();
    registerPartsInvoiceRoutes();

    // Everything else: CORS pre-flight and (optionally) a static web client.
    m_http.setMissingHandler(this, [this](const QHttpServerRequest &request, QHttpServerResponder &responder) {
        serveStatic(request, responder);
    });
    m_http.addAfterRequestHandler(this, [this](const QHttpServerRequest &, QHttpServerResponse &response) {
        QHttpHeaders headers = response.headers();
        headers.append("Access-Control-Allow-Origin", m_options.allowedOrigin.toUtf8());
        headers.append("X-Content-Type-Options", "nosniff");
        headers.append("Cache-Control", "no-store");
        response.setHeaders(std::move(headers));
    });

    // Housekeeping: forget expired challenges / sessions / rate-limit history.
    auto *housekeeping = new QTimer(this);
    connect(housekeeping, &QTimer::timeout, this, [this] {
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        m_challenges.removeIf([now](const auto &it) { return it.value().expiresAt < now; });
        m_authAttempts.clear();
        try {
            m_db->begin();
            m_db->exec(QStringLiteral("DELETE FROM refresh_tokens WHERE expires_at < now() - interval '1 day'"));
            m_db->commit();
        } catch (const ApiError &) {
            m_db->rollback();
        }
    });
    housekeeping->start(5 * 60 * 1000);

    auto *sla = new QTimer(this);
    connect(sla, &QTimer::timeout, this, &ApiServer::runSlaJob);
    sla->start(15 * 60 * 1000);
    QTimer::singleShot(0, this, &ApiServer::runSlaJob);
}

bool ApiServer::start(QString *error)
{
    QTcpServer *tcp = nullptr;
    if (!m_options.certFile.isEmpty()) {
        QFile certFile(m_options.certFile), keyFile(m_options.keyFile);
        if (!certFile.open(QIODevice::ReadOnly) || !keyFile.open(QIODevice::ReadOnly)) {
            *error = QStringLiteral("Cannot read the TLS certificate or key file.");
            return false;
        }
        const QList<QSslCertificate> chain = QSslCertificate::fromDevice(&certFile);
        const QByteArray keyData = keyFile.readAll();
        QSslKey key(keyData, QSsl::Rsa);
        if (key.isNull())
            key = QSslKey(keyData, QSsl::Ec);
        if (chain.isEmpty() || key.isNull()) {
            *error = QStringLiteral("The TLS certificate or key file is not valid PEM.");
            return false;
        }
        QSslConfiguration config = QSslConfiguration::defaultConfiguration();
        config.setLocalCertificateChain(chain);
        config.setPrivateKey(key);
        auto *ssl = new QSslServer(this);
        ssl->setSslConfiguration(config);
        tcp = ssl;
    } else {
        tcp = new QTcpServer(this);
    }
    if (!tcp->listen(QHostAddress(m_options.address), m_options.port) || !m_http.bind(tcp)) {
        *error = QStringLiteral("Cannot listen on %1:%2 - %3").arg(m_options.address).arg(m_options.port).arg(tcp->errorString());
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// request plumbing
// ---------------------------------------------------------------------------

bool ApiServer::authenticate(const QHttpServerRequest &request, AuthUser *user)
{
    const QByteArray header = request.value("Authorization");
    if (!header.startsWith("Bearer "))
        return false;
    const QByteArray token = QByteArray::fromBase64(header.mid(7).trimmed(), QByteArray::Base64UrlEncoding);
    if (token.size() != 32)
        return false;
    // Only a HASH of the token is stored, so a leaked database cannot be used to hijack sessions.
    QSqlQuery q = m_db->exec(QStringLiteral(
        "SELECT u.user_id, u.login, u.full_name, u.party::text, coalesce(u.dealer_id, 0), coalesce(u.customer_id, 0),"
        " coalesce(t.key_id, 0) FROM refresh_tokens t JOIN users u USING (user_id)"
        " WHERE t.token_hash = ? AND t.revoked_at IS NULL AND t.expires_at > now() AND u.status = 'ACTIVE'"),
        {dcrypto::hash(token)});
    if (!q.next())
        return false;
    user->id = q.value(0).toLongLong();
    user->login = q.value(1).toString();
    user->fullName = q.value(2).toString();
    user->party = q.value(3).toString();
    user->dealerId = q.value(4).toLongLong();
    user->customerId = q.value(5).toLongLong();
    user->keyId = q.value(6).toLongLong();
    QSqlQuery p = m_db->exec(QStringLiteral("SELECT ur.role_code, rp.permission_code FROM user_roles ur"
                                            " LEFT JOIN role_permissions rp USING (role_code) WHERE ur.user_id = ?"),
                             {user->id});
    while (p.next()) {
        user->roles.insert(p.value(0).toString());
        if (!p.value(1).isNull())
            user->permissions.insert(p.value(1).toString());
    }
    return true;
}

QHttpServerResponse ApiServer::call(const QHttpServerRequest &request, bool auth, const Handler &fn)
{
    try {
        Ctx c{*m_db, {}, {}, request.query(), request.remoteAddress().toString()};
        const QByteArray raw = request.body();
        if (raw.size() > kMaxBodyBytes)
            fail(413, QStringLiteral("The request is too large."));
        if (!raw.trimmed().isEmpty()) {
            QJsonParseError err;
            const QJsonDocument doc = QJsonDocument::fromJson(raw, &err);
            if (err.error != QJsonParseError::NoError || !doc.isObject())
                fail(400, QStringLiteral("The request body is not valid JSON."));
            c.body = doc.object();
        }
        m_db->begin();
        if (auth) {
            if (!authenticate(request, &c.user))
                fail(401, QStringLiteral("Your session has expired. Please sign in again."));
            m_db->setContext(c.user);
        }
        const QJsonObject result = fn(c);
        m_db->commit();
        return QHttpServerResponse(result, Status(c.status));
    } catch (const ApiError &e) {
        m_db->rollback();
        return QHttpServerResponse(QJsonObject{{"error", e.message}}, Status(e.status));
    }
}

void ApiServer::rateLimit(const QString &ip)
{
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    QList<qint64> &hits = m_authAttempts[ip];
    hits.removeIf([now](qint64 t) { return t < now - 60; });
    if (hits.size() >= m_options.authAttemptsPerMinute)
        fail(429, QStringLiteral("Too many attempts. Please wait a minute."));
    hits.append(now);
}

void ApiServer::serveStatic(const QHttpServerRequest &request, QHttpServerResponder &responder)
{
    QHttpHeaders headers;
    headers.append("Access-Control-Allow-Origin", m_options.allowedOrigin.toUtf8());
    if (request.method() == Method::Options) { // CORS pre-flight
        headers.append("Access-Control-Allow-Methods", "GET, POST, PUT, DELETE, OPTIONS");
        headers.append("Access-Control-Allow-Headers", "Authorization, Content-Type");
        headers.append("Access-Control-Max-Age", "600");
        responder.write(headers, Status::NoContent);
        return;
    }
    QString path = request.url().path();
    if (request.method() != Method::Get || path.startsWith(QLatin1String("/api/")) || m_options.webRoot.isEmpty()) {
        responder.write(QJsonDocument(QJsonObject{{"error", "Not found"}}), headers, Status::NotFound);
        return;
    }
    if (path.endsWith(QLatin1Char('/')))
        path += QLatin1String("index.html");
    const QDir root(m_options.webRoot);
    const QString file = QDir::cleanPath(root.absoluteFilePath(path.mid(1)));
    QFile f(file);
    // cleanPath + prefix check stops "../" escapes out of the web root
    if (!file.startsWith(root.absolutePath() + QLatin1Char('/')) || !QFileInfo(file).isFile() || !f.open(QIODevice::ReadOnly)) {
        responder.write(QJsonDocument(QJsonObject{{"error", "Not found"}}), headers, Status::NotFound);
        return;
    }
    headers.append("Content-Type", mimeFor(file));
    headers.append("X-Content-Type-Options", "nosniff");
    // "no-cache" + ETag: the browser keeps its copy and only asks "has it changed?".
    // An unchanged file is answered with a tiny 304 instead of the 11 MB application.
    const QFileInfo info(file);
    const QByteArray etag = '"' + QByteArray::number(info.size(), 16) + '-' + QByteArray::number(info.lastModified().toSecsSinceEpoch(), 16) + '"';
    headers.append("Cache-Control", "no-cache");
    headers.append("ETag", etag);
    if (request.value("If-None-Match") == etag) {
        responder.write(headers, Status::NotModified);
        return;
    }
    // The big WebAssembly file is shipped pre-compressed (see scripts/build_web.sh).
    QFile gz(file + QLatin1String(".gz"));
    if (request.value("Accept-Encoding").contains("gzip") && gz.open(QIODevice::ReadOnly)) {
        headers.append("Content-Encoding", "gzip");
        headers.append("Vary", "Accept-Encoding");
        responder.write(gz.readAll(), headers, Status::Ok);
        return;
    }
    responder.write(f.readAll(), headers, Status::Ok);
}

// ---------------------------------------------------------------------------
// public-key authentication (same scheme and signed texts as Dhaksha_Inventory)
// ---------------------------------------------------------------------------

void ApiServer::registerAuthRoutes()
{
    // Sign up. The client sends the PUBLIC key only, plus a signature proving it owns the
    // matching private key. The account stays locked until an administrator approves it.
    m_http.route("/api/register", Method::Post, [this](const QHttpServerRequest &r) {
        return open(r, [this](Ctx &c) {
            rateLimit(c.ip);
            const QString login = dcrypto::normalizeUsername(c.str("login"));
            const QByteArray publicKey = QByteArray::fromBase64(c.str("publicKey").toLatin1());
            const QByteArray proof = QByteArray::fromBase64(c.str("proof").toLatin1());
            static const QRegularExpression kLogin(QStringLiteral("^[a-z0-9][a-z0-9._-]{2,31}$"));
            if (!kLogin.match(login).hasMatch())
                fail(400, QStringLiteral("User name: 3-32 characters, letters, digits, dot, dash or underscore."));
            if (c.str("fullName").isEmpty())
                fail(400, QStringLiteral("Please enter your full name."));
            if (!dcrypto::verify(publicKey, dcrypto::registerMessage(login, publicKey), proof))
                fail(400, QStringLiteral("The key proof is not valid."));

            QString party = c.str("party").toUpper();
            QVariant dealerId, customerId;
            bool firstAdmin = false;
            if (!c.str("setupCode").isEmpty()) {
                // The setup code creates the first super admin and stops working once one exists.
                const bool adminExists = c.db.scalar(QStringLiteral(
                    "SELECT EXISTS (SELECT 1 FROM users u JOIN user_roles r USING (user_id)"
                    " WHERE r.role_code = 'SUPER_ADMIN' AND u.status = 'ACTIVE')")).toBool();
                // compare hashes so the comparison time does not leak the code
                if (adminExists || m_options.setupCode.isEmpty()
                    || dcrypto::hash(c.str("setupCode").toUtf8()) != dcrypto::hash(m_options.setupCode.toUtf8()))
                    fail(403, QStringLiteral("The setup code is not correct, or a super admin already exists."));
                firstAdmin = true;
                party = QStringLiteral("CHENNAI");
            } else if (party == QLatin1String("DEALER")) {
                dealerId = c.db.scalar(QStringLiteral("SELECT dealer_id FROM dealers WHERE dealer_code = ? AND status = 'ACTIVE'"),
                                       {c.str("dealerCode")});
                if (dealerId.isNull())
                    fail(400, QStringLiteral("That dealer code is not known."));
            } else if (party == QLatin1String("CUSTOMER")) {
                customerId = c.db.scalar(QStringLiteral("SELECT customer_id FROM customers WHERE customer_code = ?"),
                                         {c.str("customerCode")});
                if (customerId.isNull())
                    fail(400, QStringLiteral("That customer code is not known."));
            } else if (party != QLatin1String("CHENNAI")) {
                fail(400, QStringLiteral("Choose who you are: CHENNAI, DEALER or CUSTOMER."));
            }
            if (c.db.scalar(QStringLiteral("SELECT 1 FROM users WHERE login = ?"), {login}).isValid())
                fail(409, QStringLiteral("That user name is already taken."));
            if (c.db.scalar(QStringLiteral("SELECT 1 FROM user_keys WHERE public_key = ?"), {publicKey}).isValid())
                fail(409, QStringLiteral("That key is already registered."));

            const QString status = firstAdmin ? QStringLiteral("ACTIVE") : QStringLiteral("PENDING_APPROVAL");
            const qint64 userId = c.db.scalar(QStringLiteral(
                "INSERT INTO users (login, full_name, email, mobile, party, dealer_id, customer_id, department, status)"
                " VALUES (?,?,?,?,?::party_kind,?,?,?,?) RETURNING user_id"),
                {login, c.str("fullName").left(80), jsonBind(c.body.value("email")), jsonBind(c.body.value("mobile")), party,
                 dealerId, customerId, jsonBind(c.body.value("department")), status}).toLongLong();
            c.db.exec(QStringLiteral("INSERT INTO user_keys (user_id, public_key, fingerprint, key_origin, approved_at)"
                                     " VALUES (?,?,?,'PASSWORD_DERIVED_LEGACY', CASE WHEN ?::boolean THEN now() END)"),
                      {userId, publicKey, dcrypto::fingerprint(publicKey), firstAdmin});
            if (firstAdmin)
                c.db.exec(QStringLiteral("INSERT INTO user_roles (user_id, role_code) VALUES (?, 'SUPER_ADMIN')"), {userId});
            c.user.id = userId; // the audit row names the new account as its own actor
            c.audit(firstAdmin ? QStringLiteral("REGISTER_FIRST_ADMIN") : QStringLiteral("REGISTER"), QStringLiteral("user"),
                    userId, {}, {{"login", login}, {"party", party}});
            qInfo().noquote() << "Registered" << party << login << "key" << dcrypto::fingerprint(publicKey);
            c.status = 201;
            return QJsonObject{{"userId", userId}, {"login", login}, {"status", status},
                               {"keyFingerprint", dcrypto::fingerprint(publicKey)}};
        });
    });

    // Forgotten password: the user registers the key of a new password. It works only after an
    // administrator has compared the fingerprint and approved it; the old key is then revoked.
    m_http.route("/api/auth/reset-request", Method::Post, [this](const QHttpServerRequest &r) {
        return open(r, [this](Ctx &c) {
            rateLimit(c.ip);
            const QString login = dcrypto::normalizeUsername(c.str("login"));
            const QByteArray publicKey = QByteArray::fromBase64(c.str("publicKey").toLatin1());
            const QByteArray proof = QByteArray::fromBase64(c.str("proof").toLatin1());
            if (!dcrypto::verify(publicKey, dcrypto::registerMessage(login, publicKey), proof))
                fail(400, QStringLiteral("The key proof is not valid."));
            // The reply is the same whether or not the user exists, so user names cannot be probed.
            const QVariant userId = c.db.scalar(QStringLiteral("SELECT user_id FROM users WHERE login = ? AND status <> 'BLOCKED'"), {login});
            if (userId.isValid()
                && c.db.scalar(QStringLiteral("SELECT count(*) FROM user_keys WHERE user_id = ? AND approved_at IS NULL AND revoked_at IS NULL"),
                               {userId}).toInt() < kMaxPendingKeys
                && !c.db.scalar(QStringLiteral("SELECT 1 FROM user_keys WHERE public_key = ?"), {publicKey}).isValid()) {
                c.db.exec(QStringLiteral("INSERT INTO user_keys (user_id, public_key, fingerprint, key_origin, device_label)"
                                         " VALUES (?,?,?,'PASSWORD_DERIVED_LEGACY','password reset')"),
                          {userId, publicKey, dcrypto::fingerprint(publicKey)});
                c.user.id = userId.toLongLong();
                c.audit(QStringLiteral("KEY_RESET_REQUEST"), QStringLiteral("user"), userId);
            }
            return QJsonObject{{"ok", true}, {"keyFingerprint", dcrypto::fingerprint(publicKey)}};
        });
    });

    // Step 1 - the server hands out a fresh random number (nonce).
    m_http.route("/api/auth/challenge", Method::Post, [this](const QHttpServerRequest &r) {
        return open(r, [this](Ctx &c) {
            rateLimit(c.ip);
            if (m_challenges.size() > 20000)
                fail(503, QStringLiteral("Server busy. Try again shortly."));
            // A challenge is issued even for unknown users so nobody can probe which user names exist.
            Challenge challenge;
            challenge.login = dcrypto::normalizeUsername(c.str("login"));
            challenge.nonce = dcrypto::randomBytes(32);
            challenge.expiresAt = QDateTime::currentSecsSinceEpoch() + kChallengeTtlSeconds;
            const QString id = QString::fromLatin1(dcrypto::randomBytes(16).toHex());
            m_challenges.insert(id, challenge);
            return QJsonObject{{"challengeId", id}, {"nonce", QString::fromLatin1(challenge.nonce.toBase64())},
                               {"expiresIn", kChallengeTtlSeconds}};
        });
    });

    // Step 2 - the client returns the nonce signed with its private key; the server checks the
    // signature with a stored public key and opens a 12 hour session.
    m_http.route("/api/auth/login", Method::Post, [this](const QHttpServerRequest &r) {
        return open(r, [this](Ctx &c) {
            rateLimit(c.ip);
            // take() = every challenge can be answered exactly once -> a recorded login cannot be replayed
            const Challenge challenge = m_challenges.take(c.str("challengeId"));
            if (challenge.nonce.isEmpty() || challenge.expiresAt < QDateTime::currentSecsSinceEpoch())
                fail(401, QStringLiteral("The sign-in attempt expired. Please try again."));
            const QByteArray signature = QByteArray::fromBase64(c.str("signature").toLatin1());
            const QByteArray message = dcrypto::loginMessage(challenge.login, challenge.nonce);

            QSqlQuery q = c.db.exec(QStringLiteral(
                "SELECT k.key_id, k.public_key, k.approved_at IS NOT NULL, u.user_id, u.status FROM users u"
                " JOIN user_keys k USING (user_id) WHERE u.login = ? AND k.revoked_at IS NULL ORDER BY k.key_id"),
                {challenge.login});
            qint64 keyId = 0, userId = 0;
            bool keyApproved = false, checked = false;
            QString status;
            QByteArray publicKey;
            while (q.next()) {
                checked = true;
                if (!keyId && dcrypto::verify(q.value(1).toByteArray(), message, signature)) {
                    keyId = q.value(0).toLongLong();
                    publicKey = q.value(1).toByteArray();
                    keyApproved = q.value(2).toBool();
                    userId = q.value(3).toLongLong();
                    status = q.value(4).toString();
                }
            }
            if (!checked)
                dcrypto::verify(QByteArray(32, '\0'), message, signature); // same work for unknown users
            if (!keyId)
                fail(401, QStringLiteral("User name or password is not correct."));
            if (status == QLatin1String("BLOCKED"))
                fail(403, QStringLiteral("This account has been blocked. Contact Dhaksha."));
            if (!keyApproved || status != QLatin1String("ACTIVE"))
                fail(403, QStringLiteral("Your account is waiting for approval. Tell the administrator your key fingerprint: %1")
                              .arg(dcrypto::fingerprint(publicKey)));

            const QByteArray token = dcrypto::randomBytes(32);
            c.db.exec(QStringLiteral("INSERT INTO refresh_tokens (token_hash, user_id, key_id, family_id, expires_at)"
                                     " VALUES (?,?,?, gen_random_uuid(), now() + make_interval(hours => ?::int))"),
                      {dcrypto::hash(token), userId, keyId, kSessionHours});
            c.user.id = userId;
            c.audit(QStringLiteral("LOGIN"), QStringLiteral("user"), userId);
            return QJsonObject{{"token", QString::fromLatin1(token.toBase64(QByteArray::Base64UrlEncoding))},
                               {"expiresIn", kSessionHours * 3600}, {"keyFingerprint", dcrypto::fingerprint(publicKey)}};
        });
    });

    m_http.route("/api/auth/logout", Method::Post, [this](const QHttpServerRequest &r) {
        return open(r, [&r](Ctx &c) {
            const QByteArray token = QByteArray::fromBase64(r.value("Authorization").mid(7).trimmed(), QByteArray::Base64UrlEncoding);
            c.db.exec(QStringLiteral("UPDATE refresh_tokens SET revoked_at = now() WHERE token_hash = ? AND revoked_at IS NULL"),
                      {dcrypto::hash(token)});
            return QJsonObject{{"ok", true}};
        });
    });

    m_http.route("/api/me", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            return QJsonObject{{"user", userJson(c.user)},
                               {"keyFingerprint", c.db.scalar(QStringLiteral("SELECT fingerprint FROM user_keys WHERE key_id = ?"),
                                                              {c.user.keyId}).toString()}};
        });
    });

    m_http.route("/api/roles", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.needAny({"user.manage_all", "user.manage_own"});
            return QJsonObject{{"roles", c.db.rows(QStringLiteral(
                "SELECT r.role_code, r.scope, r.description, (SELECT coalesce(json_agg(permission_code ORDER BY permission_code), '[]')"
                " FROM role_permissions p WHERE p.role_code = r.role_code) AS permissions FROM roles r ORDER BY r.scope, r.role_code"))}};
        });
    });

    // --- user administration -------------------------------------------------
    // user.manage_all (super admin) covers everyone; user.manage_own (dealer admin) covers
    // the users of the caller's own dealer and dealer roles only.
    static const auto target = [](Ctx &c, qint64 id) {
        c.needAny({"user.manage_all", "user.manage_own"});
        const QJsonObject u = found(c.db.row(QStringLiteral("SELECT user_id, login, party, dealer_id, status FROM users WHERE user_id = ? FOR UPDATE"),
                                             {id}), QStringLiteral("User"));
        if (!c.can("user.manage_all") && u.value("dealerId").toInteger() != c.user.dealerId)
            fail(404, QStringLiteral("User not found."));
        if (id == c.user.id)
            fail(400, QStringLiteral("You cannot change your own account. Ask another administrator."));
        return u;
    };
    static const auto setRoles = [](Ctx &c, const QJsonObject &u, const QJsonArray &roles) {
        const qint64 id = u.value("userId").toInteger();
        c.db.exec(QStringLiteral("DELETE FROM user_roles WHERE user_id = ?"), {id});
        for (const QJsonValue &v : roles) {
            const QString scope = c.db.scalar(QStringLiteral("SELECT scope::text FROM roles WHERE role_code = ?"), {v.toString()}).toString();
            if (scope != u.value("party").toString())
                fail(400, QStringLiteral("Role %1 does not fit a %2 user.").arg(v.toString(), u.value("party").toString()));
            c.db.exec(QStringLiteral("INSERT INTO user_roles (user_id, role_code) VALUES (?, ?)"), {id, v.toString()});
        }
    };

    m_http.route("/api/users", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.needAny({"user.manage_all", "user.manage_own"});
            return QJsonObject{{"users", c.db.rows(QStringLiteral(
                "SELECT u.user_id, u.login, u.full_name, u.email, u.mobile, u.party, u.dealer_id, d.legal_name AS dealer_name,"
                " u.customer_id, cu.name AS customer_name, u.department, u.status, u.created_at,"
                " (SELECT coalesce(json_agg(role_code ORDER BY role_code), '[]') FROM user_roles r WHERE r.user_id = u.user_id) AS roles,"
                " (SELECT coalesce(json_agg(json_build_object('key_id', k.key_id, 'fingerprint', k.fingerprint, 'key_origin', k.key_origin,"
                "   'device_label', k.device_label, 'approved_at', k.approved_at, 'revoked_at', k.revoked_at, 'created_at', k.created_at)"
                "   ORDER BY k.key_id), '[]') FROM user_keys k WHERE k.user_id = u.user_id) AS keys"
                " FROM users u LEFT JOIN dealers d ON d.dealer_id = u.dealer_id LEFT JOIN customers cu ON cu.customer_id = u.customer_id"
                " WHERE ?::boolean OR u.dealer_id = ?::bigint ORDER BY (u.status = 'PENDING_APPROVAL') DESC, u.full_name"),
                {c.can("user.manage_all"), bindId(c.user.dealerId)})}};
        });
    });

    // Approve a new account after comparing its key fingerprint with the one the person read out.
    m_http.route("/api/users/<arg>/approve", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            const QJsonObject u = target(c, id);
            if (u.value("status").toString() != QLatin1String("PENDING_APPROVAL"))
                fail(409, QStringLiteral("This account is not waiting for approval."));
            const QJsonArray roles = c.body.value("roles").toArray();
            if (roles.isEmpty())
                fail(400, QStringLiteral("Give the user at least one role."));
            setRoles(c, u, roles);
            c.db.exec(QStringLiteral("UPDATE users SET status = 'ACTIVE' WHERE user_id = ?"), {id});
            c.db.exec(QStringLiteral("UPDATE user_keys SET approved_by = ?, approved_at = now()"
                                     " WHERE user_id = ? AND approved_at IS NULL AND revoked_at IS NULL"), {c.user.id, id});
            c.audit(QStringLiteral("USER_APPROVE"), QStringLiteral("user"), id, {}, {{"roles", roles}});
            return QJsonObject{{"ok", true}};
        });
    });

    // Approve the key of a new password (password reset). Older password keys and open sessions end.
    m_http.route("/api/users/<arg>/keys/<arg>/approve", Method::Post, [this](qint64 id, qint64 keyId, const QHttpServerRequest &r) {
        return api(r, [id, keyId](Ctx &c) {
            target(c, id);
            const int n = c.db.exec(QStringLiteral("UPDATE user_keys SET approved_by = ?, approved_at = now()"
                                                   " WHERE key_id = ? AND user_id = ? AND approved_at IS NULL AND revoked_at IS NULL"),
                                    {c.user.id, keyId, id}).numRowsAffected();
            if (n != 1)
                fail(404, QStringLiteral("No such key is waiting for approval."));
            c.db.exec(QStringLiteral("UPDATE user_keys SET revoked_at = now() WHERE user_id = ? AND key_id <> ?"
                                     " AND key_origin = 'PASSWORD_DERIVED_LEGACY' AND revoked_at IS NULL"), {id, keyId});
            c.db.exec(QStringLiteral("UPDATE refresh_tokens SET revoked_at = now() WHERE user_id = ? AND revoked_at IS NULL"), {id});
            c.audit(QStringLiteral("KEY_APPROVE"), QStringLiteral("user"), id, {}, {{"keyId", keyId}});
            return QJsonObject{{"ok", true}};
        });
    });

    m_http.route("/api/users/<arg>/status", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            const QJsonObject u = target(c, id);
            const QString status = c.str("status");
            if (status != QLatin1String("ACTIVE") && status != QLatin1String("BLOCKED"))
                fail(400, QStringLiteral("Status must be ACTIVE or BLOCKED."));
            if (u.value("status").toString() == QLatin1String("PENDING_APPROVAL") && status == QLatin1String("ACTIVE"))
                fail(409, QStringLiteral("Approve this account instead."));
            c.db.exec(QStringLiteral("UPDATE users SET status = ? WHERE user_id = ?"), {status, id});
            if (status == QLatin1String("BLOCKED"))
                c.db.exec(QStringLiteral("UPDATE refresh_tokens SET revoked_at = now() WHERE user_id = ? AND revoked_at IS NULL"), {id});
            c.audit(QStringLiteral("USER_STATUS"), QStringLiteral("user"), id, {{"status", u.value("status")}}, {{"status", status}});
            return QJsonObject{{"ok", true}};
        });
    });

    m_http.route("/api/users/<arg>/roles", Method::Put, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            const QJsonObject u = target(c, id);
            setRoles(c, u, c.body.value("roles").toArray());
            c.audit(QStringLiteral("USER_ROLES"), QStringLiteral("user"), id, {}, {{"roles", c.body.value("roles")}});
            return QJsonObject{{"ok", true}};
        });
    });

    // --- notifications and audit ----------------------------------------------
    m_http.route("/api/notifications", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            return QJsonObject{{"notifications", c.db.rows(QStringLiteral(
                "SELECT notification_id, event_type, crash_id, invoice_id, title, body, created_at, read_at"
                " FROM notifications WHERE recipient_id = ? ORDER BY notification_id DESC LIMIT 200"), {c.user.id})}};
        });
    });
    m_http.route("/api/notifications/<arg>/read", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.db.exec(QStringLiteral("UPDATE notifications SET read_at = coalesce(read_at, now()) WHERE notification_id = ? AND recipient_id = ?"),
                      {id, c.user.id});
            return QJsonObject{{"ok", true}};
        });
    });
    m_http.route("/api/audit", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.need("user.manage_all");
            return QJsonObject{{"audit", c.db.rows(QStringLiteral(
                "SELECT a.audit_id, a.at, a.actor_id, u.login AS actor_login, a.action, a.entity_type, a.entity_id, a.crash_id,"
                " a.invoice_id, a.old_value, a.new_value, a.remarks, host(a.ip) AS ip FROM audit_logs a LEFT JOIN users u ON u.user_id = a.actor_id"
                " WHERE (?::text IS NULL OR a.entity_type = ?::text) AND (?::bigint IS NULL OR a.crash_id = ?::bigint)"
                " AND (?::bigint IS NULL OR a.invoice_id = ?::bigint) ORDER BY a.audit_id DESC LIMIT 500"),
                {jsonBind(c.q("entityType")), jsonBind(c.q("entityType")), bindId(c.q("crashId").toLongLong()),
                 bindId(c.q("crashId").toLongLong()), bindId(c.q("invoiceId").toLongLong()), bindId(c.q("invoiceId").toLongLong())})}};
        });
    });
}

// ---------------------------------------------------------------------------
// 15-day SLA: bands and escalations come from sla_policies
// ---------------------------------------------------------------------------

void ApiServer::loadSlaPolicy()
{
    // The schema's column defaults hold the approved bands and escalation days.
    m_db->exec(QStringLiteral("INSERT INTO sla_policies (name) SELECT 'Default 15-day SLA' WHERE NOT EXISTS (SELECT 1 FROM sla_policies)"));
    const QJsonObject p = m_db->row(QStringLiteral("SELECT bands, escalations, target_days FROM sla_policies"
                                                   " WHERE effective_from <= current_date ORDER BY effective_from DESC, policy_id DESC LIMIT 1"));
    m_slaBands = p.value("bands").toArray();
    m_slaEscalations = p.value("escalations").toArray();
    m_slaTargetDays = p.value("targetDays").toInt(15);
}

QString ApiServer::slaBand(int ageDays) const
{
    for (const QJsonValue &v : m_slaBands) {
        const QJsonObject b = v.toObject();
        if (b.value("to").isNull() || ageDays <= b.value("to").toInt())
            return b.value("band").toString();
    }
    return QStringLiteral("RED");
}

void ApiServer::runSlaJob()
{
    try {
        m_db->begin();
        m_db->setSystemContext();
        loadSlaPolicy();
        // The clock runs from first submission until every category is settled; it never pauses.
        QSqlQuery q = m_db->exec(QStringLiteral(
            "SELECT invoice_id, invoice_no, dealer_id, crash_id, current_date - first_submitted_at::date FROM crash_invoices"
            " WHERE first_submitted_at IS NOT NULL AND status NOT IN ('FULLY_PAID', 'REJECTED')"));
        struct Open { qint64 id; QString no; qint64 dealer; qint64 crash; int age; };
        QList<Open> open;
        while (q.next())
            open.append({q.value(0).toLongLong(), q.value(1).toString(), q.value(2).toLongLong(), q.value(3).toLongLong(), q.value(4).toInt()});
        for (const Open &inv : open) {
            for (const QJsonValue &v : m_slaEscalations) {
                const QJsonObject e = v.toObject();
                const int day = e.value("day").toInt();
                if (inv.age < day)
                    continue;
                const QString kind = e.value("kind").toString();
                const QString detail = QString::fromUtf8(QJsonDocument(e).toJson(QJsonDocument::Compact));
                const int added = m_db->exec(QStringLiteral(
                    "INSERT INTO invoice_sla_events (invoice_id, event, detail) SELECT ?::bigint, ?::text, ?::jsonb WHERE NOT EXISTS"
                    " (SELECT 1 FROM invoice_sla_events WHERE invoice_id = ?::bigint AND event IN ('ESCALATION', 'BREACH')"
                    "  AND (detail->>'day')::int = ?::int)"),
                    {inv.id, kind == QLatin1String("BREACH") ? QStringLiteral("BREACH") : QStringLiteral("ESCALATION"), detail, inv.id, day})
                    .numRowsAffected();
                if (added < 1)
                    continue; // already raised
                m_db->exec(QStringLiteral(
                    "WITH n AS (INSERT INTO notifications (event_type, dedupe_key, recipient_id, dealer_id, crash_id, invoice_id, title, body)"
                    " SELECT ?::text, ?::text || u.user_id::text, u.user_id, ?::bigint, ?::bigint, ?::bigint, ?::text, ?::text"
                    " FROM users u JOIN user_roles r USING (user_id) WHERE r.role_code = ?::text AND u.status = 'ACTIVE'"
                    " ON CONFLICT (dedupe_key) DO NOTHING RETURNING notification_id)"
                    " INSERT INTO notification_deliveries (notification_id, channel, status) SELECT notification_id, 'IN_APP', 'DELIVERED' FROM n"),
                    {QStringLiteral("SLA_") + kind, QStringLiteral("SLA:%1:%2:").arg(inv.id).arg(day), inv.dealer, inv.crash, inv.id,
                     QStringLiteral("Invoice %1: day %2 of %3").arg(inv.no).arg(inv.age).arg(m_slaTargetDays),
                     QStringLiteral("Invoice %1 was first submitted %2 days ago and is not fully paid (%3).").arg(inv.no).arg(inv.age).arg(kind),
                     e.value("to").toString()});
            }
        }
        m_db->commit();
    } catch (const ApiError &e) {
        m_db->rollback();
        qWarning().noquote() << "SLA job failed:" << e.message;
    }
}
