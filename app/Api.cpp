#include "Api.h"

#include <QClipboard>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QUrl>
#include <QDesktopServices>
#include <QFileDialog>
#include <QFileInfo>
#include <QRegularExpression>
#include <QGuiApplication>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QUuid>

#ifndef CRM_APP_VERSION
#define CRM_APP_VERSION "1.0"
#endif

#ifdef Q_OS_WASM
#include <emscripten.h>
#endif

namespace {
QString dataDir()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    return dir;
}
} // namespace

Api::Api(QObject *parent) : QObject(parent)
{
#ifdef Q_OS_WASM
    // In a browser the application talks to the server that published the page.
    m_serverUrl = QString::fromUtf8(emscripten_run_script_string("window.location.origin"));
#else
    m_serverUrl = QSettings().value(QStringLiteral("serverUrl")).toString();
#endif
    // Waiting crash reports are retried every half minute while somebody is signed in.
    m_outboxTimer.setInterval(30000);
    connect(&m_outboxTimer, &QTimer::timeout, this, [this] {
        if (offlineSession())
            resumeSession();
        else
            flushOutbox();
    });
    m_outboxTimer.start();
}

bool Api::fixedServer() const
{
#ifdef Q_OS_WASM
    return true;
#else
    return false;
#endif
}

QString Api::version() const
{
    return QStringLiteral(CRM_APP_VERSION);
}

void Api::setServerUrl(const QString &url)
{
    QString clean = url.trimmed();
    clean.remove(QLatin1Char(' '));
    while (clean.endsWith(QLatin1Char('/')))
        clean.chop(1);
    // "crm.example.com" typed without the scheme: use HTTPS, except for plain addresses on a local network.
    if (!clean.isEmpty() && !clean.startsWith(QLatin1String("http://"), Qt::CaseInsensitive)
        && !clean.startsWith(QLatin1String("https://"), Qt::CaseInsensitive)) {
        const bool local = clean.startsWith(QLatin1String("localhost")) || clean.at(0).isDigit();
        clean.prepend(local ? QLatin1String("http://") : QLatin1String("https://"));
    }
    if (clean == m_serverUrl || fixedServer())
        return;
    m_serverUrl = clean;
    QSettings().setValue(QStringLiteral("serverUrl"), clean);
    emit serverUrlChanged();
}

QString Api::lastLogin() const
{
    return QSettings().value(QStringLiteral("lastLogin")).toString();
}

void Api::setBusy(bool busy, const QString &text)
{
    m_busy = busy;
    m_busyText = text;
    emit busyChanged();
}

void Api::setOnline(bool online)
{
    if (m_online == online)
        return;
    m_online = online;
    emit onlineChanged();
    if (online)
        flushOutbox();
}

void Api::clearSession()
{
    m_token.clear();
    m_keys.wipe();
    m_user.clear();
    m_fingerprint.clear();
    emit userChanged();
}

bool Api::can(const QString &permission) const
{
    return m_user.value(QStringLiteral("permissions")).toStringList().contains(permission);
}

// ---------------------------------------------------------------------------
// HTTP
// ---------------------------------------------------------------------------

void Api::send(const QString &method, const QString &path, const QJsonObject &body, bool hasBody, const Reply &done)
{
    if (m_serverUrl.isEmpty()) {
        done(false, 0, {}, tr("Enter the server address first."));
        return;
    }
    QNetworkRequest request(QUrl(m_serverUrl + path));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QByteArrayLiteral("application/json"));
    if (!m_token.isEmpty())
        request.setRawHeader("Authorization", "Bearer " + m_token);
    request.setTransferTimeout(30000);
    const QByteArray payload = hasBody ? QJsonDocument(body).toJson(QJsonDocument::Compact) : QByteArray();
    QNetworkReply *reply = m_net.sendCustomRequest(request, method.toLatin1(), payload);
    connect(reply, &QNetworkReply::finished, this, [this, reply, done] {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QJsonObject data = QJsonDocument::fromJson(reply->readAll()).object();
        setOnline(status != 0);
        if (status >= 200 && status < 300) {
            done(true, status, data, {});
            return;
        }
        QString error = data.value(QLatin1String("error")).toString();
        if (error.isEmpty())
            error = status == 0 ? tr("Cannot reach the server at %1. Check the connection and the server address.").arg(m_serverUrl)
                                : tr("The server reported an error (%1).").arg(status);
        const bool hadSession = !m_token.isEmpty();
        done(false, status, data, error);
        if (status == 401 && hadSession && !m_token.isEmpty()) {
            clearSession();
            emit sessionExpired();
        } else if (status == 401 && offlineSession()) {
            resumeSession(); // the server is back: sign in for real
        }
    });
}

void Api::call(const QString &method, const QString &path, const QVariant &body, const QJSValue &callback)
{
    const bool hasBody = body.isValid() && !body.isNull();
    send(method, path, QJsonObject::fromVariantMap(body.toMap()), hasBody,
         [this, callback](bool ok, int status, const QJsonObject &data, const QString &error) {
             if (!callback.isCallable())
                 return;
             QJSValue cb = callback;
             cb.call({QJSValue(ok), qjsEngine(this)->toScriptValue(data.toVariantMap()), QJSValue(error), QJSValue(status)});
         });
}

QString Api::cacheFile(const QString &path) const
{
    // One file per user, server and request: another user of the same phone never sees it.
    const QByteArray key = (m_serverUrl + QLatin1Char('|') + m_user.value(QStringLiteral("login")).toString() + QLatin1Char('|') + path).toUtf8();
    const QString dir = dataDir() + QStringLiteral("/cache");
    QDir().mkpath(dir);
    return dir + QLatin1Char('/') + QString::fromLatin1(QCryptographicHash::hash(key, QCryptographicHash::Sha256).toHex().left(32)) + QStringLiteral(".json");
}

void Api::get(const QString &path, const QJSValue &callback)
{
    const QString file = cacheFile(path);
    send(QStringLiteral("GET"), path, {}, false, [this, callback, file](bool ok, int status, const QJsonObject &data, const QString &error) {
        QJSValue cb = callback;
        QJSEngine *engine = qjsEngine(this);
        if (ok) {
            QSaveFile out(file);
            if (out.open(QIODevice::WriteOnly)) {
                out.write(QJsonDocument(data).toJson(QJsonDocument::Compact));
                out.commit();
            }
            if (cb.isCallable())
                cb.call({QJSValue(true), engine->toScriptValue(data.toVariantMap()), QJSValue(QString()), QJSValue(false)});
            return;
        }
        QFile in(file);
        if (status == 0 && in.open(QIODevice::ReadOnly)) { // no connection: show what was seen last
            const QJsonObject cached = QJsonDocument::fromJson(in.readAll()).object();
            if (cb.isCallable())
                cb.call({QJSValue(true), engine->toScriptValue(cached.toVariantMap()), QJSValue(QString()), QJSValue(true)});
            return;
        }
        if (cb.isCallable())
            cb.call({QJSValue(false), engine->toScriptValue(QVariantMap()), QJSValue(error), QJSValue(false)});
    });
}

// ---------------------------------------------------------------------------
// outbox: work done without a connection
// ---------------------------------------------------------------------------

QString Api::outboxFile() const
{
    return dataDir() + QStringLiteral("/outbox.json");
}

QJsonArray Api::readOutbox() const
{
    QFile in(outboxFile());
    return in.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(in.readAll()).array() : QJsonArray();
}

void Api::writeOutbox(const QJsonArray &items)
{
    QSaveFile out(outboxFile());
    if (out.open(QIODevice::WriteOnly)) {
        out.write(QJsonDocument(items).toJson(QJsonDocument::Compact));
        out.commit();
    }
    emit outboxChanged();
}

QVariantList Api::outbox() const
{
    // Only the signed-in user's own waiting items are shown and sent.
    QVariantList mine;
    const QString login = m_user.value(QStringLiteral("login")).toString();
    const QJsonArray all = readOutbox();
    for (const QJsonValue &v : all)
        if (v.toObject().value(QLatin1String("login")).toString() == login && v.toObject().value(QLatin1String("server")).toString() == m_serverUrl)
            mine.append(v.toObject().toVariantMap());
    return mine;
}

void Api::postOrQueue(const QString &path, const QVariantMap &body, const QString &title, const QJSValue &callback)
{
    const QJsonObject json = QJsonObject::fromVariantMap(body);
    send(QStringLiteral("POST"), path, json, true, [this, callback, path, json, title](bool ok, int status, const QJsonObject &data, const QString &error) {
        QJSValue cb = callback;
        QJSEngine *engine = qjsEngine(this);
        // A browser tab keeps nothing when it is closed, so nothing waits in an outbox there.
        if (!ok && status == 0 && !fixedServer() && !json.value(QLatin1String("clientRef")).toString().isEmpty()) {
            QJsonArray items = readOutbox();
            items.append(QJsonObject{{"clientRef", json.value(QLatin1String("clientRef"))}, {"path", path}, {"body", json}, {"title", title},
                                     {"queuedAt", nowIso()}, {"login", m_user.value(QStringLiteral("login")).toString()}, {"server", m_serverUrl}});
            writeOutbox(items);
            if (cb.isCallable())
                cb.call({QJSValue(true), engine->toScriptValue(QVariantMap()), QJSValue(QString()), QJSValue(true)});
            return;
        }
        if (cb.isCallable())
            cb.call({QJSValue(ok), engine->toScriptValue(data.toVariantMap()), QJSValue(error), QJSValue(false)});
    });
}

void Api::flushOutbox()
{
    if (offlineSession()) {
        resumeSession();
        return;
    }
    if (m_delivering || m_token.isEmpty() || outbox().isEmpty())
        return;
    m_delivering = true;
    deliverNext();
}

void Api::deliverNext()
{
    const QVariantList mine = outbox();
    if (mine.isEmpty() || m_token.isEmpty()) {
        m_delivering = false;
        return;
    }
    const QJsonObject item = QJsonObject::fromVariantMap(mine.first().toMap());
    send(QStringLiteral("POST"), item.value(QLatin1String("path")).toString(), item.value(QLatin1String("body")).toObject(), true,
         [this, item](bool ok, int status, const QJsonObject &, const QString &error) {
             if (!ok && (status == 0 || status == 401 || status >= 500)) { // still no connection: keep it and try later
                 m_delivering = false;
                 return;
             }
             dropOutboxItem(item.value(QLatin1String("clientRef")).toString());
             if (ok)
                 emit outboxDelivered(item.value(QLatin1String("title")).toString());
             else // the server refused it for good (for example the drone is not known)
                 emit outboxRefused(item.value(QLatin1String("title")).toString(), error);
             deliverNext();
         });
}

void Api::dropOutboxItem(const QString &clientRef)
{
    QJsonArray kept;
    const QJsonArray all = readOutbox();
    for (const QJsonValue &v : all)
        if (v.toObject().value(QLatin1String("clientRef")).toString() != clientRef)
            kept.append(v);
    writeOutbox(kept);
}

// ---------------------------------------------------------------------------
// public-key sign-in (client half)
// ---------------------------------------------------------------------------

void Api::login(const QString &login, const QString &password)
{
    if (m_busy)
        return;
    const QString name = dcrypto::normalizeUsername(login);
    if (name.isEmpty() || password.isEmpty()) {
        emit loginFailed(tr("Enter your user name and password."));
        return;
    }
    setBusy(true, tr("Unlocking your key…"));
    // Give the screen one frame to show the spinner: the key derivation is deliberately slow.
    QTimer::singleShot(60, this, [this, name, password] {
        m_keys = dcrypto::deriveKeyPair(name, password); // password -> private key, on this device only
        if (!m_keys.isValid()) {
            setBusy(false);
            emit loginFailed(tr("Not enough memory to unlock the key."));
            return;
        }
        startChallenge(name);
    });
}

namespace {
QString offlineKey(const QString &server, const QString &login)
{
    return QStringLiteral("offline/") + QString::fromLatin1(QCryptographicHash::hash((server + QLatin1Char('|') + login).toUtf8(), QCryptographicHash::Sha256).toHex().left(24));
}
} // namespace

void Api::startChallenge(const QString &login)
{
    setBusy(true, tr("Signing in…"));
    send(QStringLiteral("POST"), QStringLiteral("/api/auth/challenge"), {{"login", login}}, true,
         [this, login](bool ok, int status, const QJsonObject &data, const QString &error) {
             if (!ok) {
                 if (status == 0 && unlockOffline(login)) // no connection, but this person has signed in here before
                     return;
                 m_keys.wipe();
                 setBusy(false);
                 emit loginFailed(error);
                 return;
             }
             // Only the signature of the server's random challenge is sent back.
             const QByteArray nonce = QByteArray::fromBase64(data.value("nonce").toString().toLatin1());
             const QByteArray signature = dcrypto::sign(m_keys, dcrypto::loginMessage(login, nonce));
             const QByteArray publicKey = m_keys.publicKey;
             m_keys.wipe();
             const QJsonObject body{{"challengeId", data.value("challengeId")}, {"signature", QString::fromLatin1(signature.toBase64())}};
             send(QStringLiteral("POST"), QStringLiteral("/api/auth/login"), body, true,
                  [this, login, publicKey](bool ok, int status, const QJsonObject &data, const QString &error) {
                      if (!ok) {
                          setBusy(false);
                          emit loginFailed(error);
                          return;
                      }
                      m_token = data.value("token").toString().toLatin1();
                      finishLogin(login, publicKey);
                  });
         });
}

// Who am I, what am I allowed to do, and the lists of allowed values.
void Api::finishLogin(const QString &login, const QByteArray &publicKey)
{
    send(QStringLiteral("GET"), QStringLiteral("/api/me"), {}, false, [this, login, publicKey](bool ok, int, const QJsonObject &me, const QString &error) {
        if (!ok) {
            m_token.clear();
            m_resuming = false;
            setBusy(false);
            emit loginFailed(error);
            return;
        }
        send(QStringLiteral("GET"), QStringLiteral("/api/meta"), {}, false, [this, login, publicKey, me](bool, int, const QJsonObject &meta, const QString &) {
            setBusy(false);
            m_resuming = false;
            m_meta = meta.toVariantMap();
            m_user = me.value("user").toObject().toVariantMap();
            m_fingerprint = me.value("keyFingerprint").toString();
            QSettings settings;
            settings.setValue(QStringLiteral("lastLogin"), login);
            // Remembered for opening the app without a connection: the PUBLIC key and the profile. No secret.
            const QJsonObject remembered{{"publicKey", QString::fromLatin1(publicKey.toBase64())}, {"me", me}, {"meta", meta}};
            settings.setValue(offlineKey(m_serverUrl, login), QJsonDocument(remembered).toJson(QJsonDocument::Compact));
            emit metaChanged();
            emit userChanged();
            emit outboxChanged();
            flushOutbox();
        });
    });
}

bool Api::unlockOffline(const QString &login)
{
    const QJsonObject remembered = QJsonDocument::fromJson(QSettings().value(offlineKey(m_serverUrl, login)).toByteArray()).object();
    if (remembered.isEmpty())
        return false;
    setBusy(false);
    if (QByteArray::fromBase64(remembered.value("publicKey").toString().toLatin1()) != m_keys.publicKey) {
        m_keys.wipe();
        emit loginFailed(tr("There is no connection, and the password does not match the one last used on this device."));
        return true;
    }
    // The private key stays in memory so that the real sign-in can follow when the server is reachable.
    const QJsonObject me = remembered.value("me").toObject();
    m_meta = remembered.value("meta").toObject().toVariantMap();
    m_user = me.value("user").toObject().toVariantMap();
    m_fingerprint = me.value("keyFingerprint").toString();
    emit metaChanged();
    emit userChanged();
    emit outboxChanged();
    return true;
}

void Api::resumeSession()
{
    if (m_resuming || !offlineSession() || !m_keys.isValid())
        return;
    m_resuming = true;
    send(QStringLiteral("POST"), QStringLiteral("/api/auth/challenge"), {{"login", m_user.value(QStringLiteral("login")).toString()}}, true,
         [this](bool ok, int status, const QJsonObject &data, const QString &) {
             if (!ok) {
                 m_resuming = false;
                 if (status != 0) { // the server answers but refuses this account (blocked, or the password was changed)
                     clearSession();
                     emit sessionExpired();
                 }
                 return;
             }
             const QString login = m_user.value(QStringLiteral("login")).toString();
             const QByteArray nonce = QByteArray::fromBase64(data.value("nonce").toString().toLatin1());
             const QByteArray signature = dcrypto::sign(m_keys, dcrypto::loginMessage(login, nonce));
             const QByteArray publicKey = m_keys.publicKey;
             const QJsonObject body{{"challengeId", data.value("challengeId")}, {"signature", QString::fromLatin1(signature.toBase64())}};
             send(QStringLiteral("POST"), QStringLiteral("/api/auth/login"), body, true,
                  [this, login, publicKey](bool ok, int status, const QJsonObject &data, const QString &) {
                      if (!ok) {
                          m_resuming = false;
                          if (status != 0) {
                              clearSession();
                              emit sessionExpired();
                          }
                          return;
                      }
                      m_keys.wipe();
                      m_token = data.value("token").toString().toLatin1();
                      finishLogin(login, publicKey);
                  });
         });
}

void Api::registerAccount(const QVariantMap &profile, const QString &password)
{
    if (m_busy)
        return;
    const QString name = dcrypto::normalizeUsername(profile.value("login").toString());
    if (name.size() < 3) {
        emit loginFailed(tr("Choose a user name with at least 3 characters."));
        return;
    }
    if (password.size() < 10) {
        emit loginFailed(tr("Choose a password with at least 10 characters. It protects your key."));
        return;
    }
    setBusy(true, tr("Creating your key…"));
    QTimer::singleShot(60, this, [this, name, profile, password] {
        dcrypto::KeyPair keys = dcrypto::deriveKeyPair(name, password);
        if (!keys.isValid()) {
            setBusy(false);
            emit loginFailed(tr("Not enough memory to create the key."));
            return;
        }
        QJsonObject body;
        for (auto it = profile.begin(); it != profile.end(); ++it)
            if (!it.value().toString().trimmed().isEmpty())
                body.insert(it.key(), it.value().toString().trimmed());
        body.insert("login", name);
        // Only the PUBLIC key is sent. The proof shows that we hold the matching private key.
        body.insert("publicKey", QString::fromLatin1(keys.publicKey.toBase64()));
        body.insert("proof", QString::fromLatin1(dcrypto::sign(keys, dcrypto::registerMessage(name, keys.publicKey)).toBase64()));
        keys.wipe();
        send(QStringLiteral("POST"), QStringLiteral("/api/register"), body, true,
             [this, name](bool ok, int, const QJsonObject &data, const QString &error) {
                 setBusy(false);
                 if (ok)
                     emit registered(name, data.value("status").toString() != QLatin1String("ACTIVE"), data.value("keyFingerprint").toString());
                 else
                     emit loginFailed(error);
             });
    });
}

void Api::requestPasswordReset(const QString &login, const QString &newPassword)
{
    if (m_busy)
        return;
    const QString name = dcrypto::normalizeUsername(login);
    if (name.isEmpty() || newPassword.size() < 10) {
        emit loginFailed(tr("Enter your user name and a new password with at least 10 characters."));
        return;
    }
    setBusy(true, tr("Creating your new key…"));
    QTimer::singleShot(60, this, [this, name, newPassword] {
        dcrypto::KeyPair keys = dcrypto::deriveKeyPair(name, newPassword);
        if (!keys.isValid()) {
            setBusy(false);
            emit loginFailed(tr("Not enough memory to create the key."));
            return;
        }
        const QJsonObject body{{"login", name}, {"publicKey", QString::fromLatin1(keys.publicKey.toBase64())},
                               {"proof", QString::fromLatin1(dcrypto::sign(keys, dcrypto::registerMessage(name, keys.publicKey)).toBase64())}};
        keys.wipe();
        send(QStringLiteral("POST"), QStringLiteral("/api/auth/reset-request"), body, true,
             [this](bool ok, int, const QJsonObject &data, const QString &error) {
                 setBusy(false);
                 if (ok)
                     emit resetRequested(data.value("keyFingerprint").toString());
                 else
                     emit loginFailed(error);
             });
    });
}

void Api::logout()
{
    if (m_user.isEmpty())
        return;
    if (!m_token.isEmpty())
        send(QStringLiteral("POST"), QStringLiteral("/api/auth/logout"), {}, true, [](bool, int, const QJsonObject &, const QString &) {});
    clearSession();
}

// ---------------------------------------------------------------------------
// small helpers for QML
// ---------------------------------------------------------------------------

QString Api::newUuid() const
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

QString Api::nowIso() const
{
    // Always with an explicit offset ("+05:30", "+00:00"), never "Z": pages cut the offset off the end.
    const QDateTime now = QDateTime::currentDateTime();
    const int offset = now.offsetFromUtc();
    const QString sign = offset < 0 ? QStringLiteral("-") : QStringLiteral("+");
    return now.toString(QStringLiteral("yyyy-MM-ddTHH:mm:ss")) + sign
           + QStringLiteral("%1:%2").arg(qAbs(offset) / 3600, 2, 10, QLatin1Char('0')).arg((qAbs(offset) % 3600) / 60, 2, 10, QLatin1Char('0'));
}

QString Api::today() const
{
    return QDate::currentDate().toString(Qt::ISODate);
}

void Api::copyText(const QString &text)
{
    QGuiApplication::clipboard()->setText(text);
}

// ---------------------------------------------------------------------------
// export to a file
// ---------------------------------------------------------------------------

namespace {
// "customerPriceInclGst" -> "Customer price incl gst"
QString columnTitle(const QString &key)
{
    QString out;
    for (const QChar ch : key) {
        if (ch.isUpper() && !out.isEmpty())
            out += QLatin1Char(' ');
        out += out.isEmpty() ? ch.toUpper() : ch.toLower();
    }
    return out;
}

QString csvCell(const QVariant &value)
{
    QString text = value.typeId() == QMetaType::Bool ? (value.toBool() ? QStringLiteral("yes") : QStringLiteral("no")) : value.toString();
    // a cell that a spreadsheet would run as a formula is written as text
    if (!text.isEmpty() && QStringLiteral("=+-@").contains(text.at(0)) && value.typeId() == QMetaType::QString)
        text.prepend(QLatin1Char('\''));
    if (text.contains(QLatin1Char(',')) || text.contains(QLatin1Char('"')) || text.contains(QLatin1Char('\n')))
        text = QLatin1Char('"') + text.replace(QLatin1Char('"'), QLatin1String("\"\"")) + QLatin1Char('"');
    return text;
}
} // namespace

QString Api::exportRows(const QString &name, const QVariantList &rows)
{
    if (rows.isEmpty())
        return tr("There is nothing to export.");
    // columns: every field that holds a plain value, in the order of first appearance
    QStringList columns;
    for (const QVariant &row : rows) {
        const QVariantMap map = row.toMap();
        for (auto it = map.cbegin(); it != map.cend(); ++it) {
            const int type = it.value().typeId();
            if (type != QMetaType::QVariantMap && type != QMetaType::QVariantList && !columns.contains(it.key()))
                columns << it.key();
        }
    }
    QStringList lines;
    QStringList header;
    for (const QString &c : std::as_const(columns))
        header << csvCell(columnTitle(c));
    lines << header.join(QLatin1Char(','));
    for (const QVariant &row : rows) {
        const QVariantMap map = row.toMap();
        QStringList cells;
        for (const QString &c : std::as_const(columns))
            cells << csvCell(map.value(c));
        lines << cells.join(QLatin1Char(','));
    }
    // the byte order mark makes Excel read the file as UTF-8 (rupee sign, Tamil names)
    const QByteArray csv = QByteArray("\xEF\xBB\xBF") + lines.join(QLatin1String("\r\n")).toUtf8() + "\r\n";
    QString file = name;
    file.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_-]+")), QStringLiteral("-"));
    file = QStringLiteral("dhaksha-crm-%1-%2.csv").arg(file.toLower(), QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmm")));
#ifdef Q_OS_WASM
    EM_ASM({
        const bytes = HEAPU8.slice($0, $0 + $1);
        const link = document.createElement('a');
        link.href = URL.createObjectURL(new Blob([bytes], { type: 'text/csv' }));
        link.download = UTF8ToString($2);
        document.body.appendChild(link);
        link.click();
        link.remove();
        setTimeout(() => URL.revokeObjectURL(link.href), 10000);
    }, csv.constData(), int(csv.size()), file.toUtf8().constData());
    return tr("%1 rows exported to %2 (see your browser's downloads).").arg(rows.size()).arg(file);
#else
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (dir.isEmpty() || !QDir().mkpath(dir))
        dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    QDir().mkpath(dir);
    QSaveFile out(QDir(dir).filePath(file));
    if (!out.open(QIODevice::WriteOnly) || out.write(csv) != csv.size() || !out.commit())
        return tr("The file could not be written to %1.").arg(dir);
    return tr("%1 rows exported to %2").arg(rows.size()).arg(QDir::toNativeSeparators(out.fileName()));
#endif
}

void Api::pickFile(const QString &nameFilter, const QJSValue &callback)
{
    // getOpenFileContent works on a computer, on Android and inside the browser sandbox.
    QFileDialog::getOpenFileContent(nameFilter, [callback](const QString &fileName, const QByteArray &content) {
        if (fileName.isEmpty() || !callback.isCallable())
            return;
        QJSValue cb = callback;
        cb.call({QJSValue(QFileInfo(fileName).fileName()), QJSValue(QString::fromLatin1(content.toBase64())), QJSValue(QString::fromUtf8(content))});
    });
}

QString Api::openDocument(const QString &fileName, const QString &html)
{
    const QByteArray bytes = html.toUtf8();
    QString file = fileName;
    file.replace(QRegularExpression(QStringLiteral("[^A-Za-z0-9_.-]+")), QStringLiteral("-"));
#ifdef Q_OS_WASM
    // A new tab with the page; if the browser blocks the tab, the same page is downloaded instead.
    EM_ASM({
        const blob = new Blob([HEAPU8.slice($0, $0 + $1)], { type: 'text/html' });
        const address = URL.createObjectURL(blob);
        const tab = window.open(address, '_blank');
        if (!tab) {
            const link = document.createElement('a');
            link.href = address; link.download = UTF8ToString($2);
            document.body.appendChild(link); link.click(); link.remove();
        }
        setTimeout(() => URL.revokeObjectURL(address), 60000);
    }, bytes.constData(), int(bytes.size()), file.toUtf8().constData());
    return tr("The invoice is open in a new tab (or in your downloads). Print it there or save it as PDF.");
#else
    QString dir = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (dir.isEmpty() || !QDir().mkpath(dir))
        dir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    QDir().mkpath(dir);
    QSaveFile out(QDir(dir).filePath(file));
    if (!out.open(QIODevice::WriteOnly) || out.write(bytes) != bytes.size() || !out.commit())
        return tr("The file could not be written to %1.").arg(dir);
    const bool opened = !qEnvironmentVariableIsSet("CRM_NO_OPEN") && QDesktopServices::openUrl(QUrl::fromLocalFile(out.fileName()));
    return opened ? tr("The invoice is open in your browser (saved as %1). Print it there or save it as PDF.").arg(QDir::toNativeSeparators(out.fileName()))
                  : tr("The invoice is saved as %1. Open it in a browser to print it.").arg(QDir::toNativeSeparators(out.fileName()));
#endif
}
