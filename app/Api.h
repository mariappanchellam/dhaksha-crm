// Bridge between the QML user interface and the CRM server.
//  * public-key sign-in: the password becomes a private key on this device and is never sent
//  * JSON over HTTP for every page
//  * offline support: the last answer of every list is kept on the device, and crash reports
//    and inspections written without a connection wait in an outbox until the server answers
//  * offline unlock: somebody who has signed in on this device before can open the app without
//    a connection. The password is checked against the PUBLIC key remembered from that sign-in;
//    the real sign-in follows by itself as soon as the server can be reached.
// Nothing secret is stored: the private key and the session live in memory only.
#pragma once

#include "crypto.h"

#include <QJSValue>
#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QQmlEngine>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

class Api : public QObject
{
    Q_OBJECT
    QML_ELEMENT
    QML_SINGLETON
    Q_PROPERTY(QString serverUrl READ serverUrl WRITE setServerUrl NOTIFY serverUrlChanged)
    Q_PROPERTY(bool loggedIn READ loggedIn NOTIFY userChanged)
    Q_PROPERTY(bool offlineSession READ offlineSession NOTIFY userChanged)
    Q_PROPERTY(QVariantMap user READ user NOTIFY userChanged)
    Q_PROPERTY(QString party READ party NOTIFY userChanged)
    Q_PROPERTY(QString keyFingerprint READ keyFingerprint NOTIFY userChanged)
    Q_PROPERTY(QString lastLogin READ lastLogin NOTIFY userChanged)
    Q_PROPERTY(QVariantMap meta READ meta NOTIFY metaChanged)
    Q_PROPERTY(bool busy READ busy NOTIFY busyChanged)
    Q_PROPERTY(QString busyText READ busyText NOTIFY busyChanged)
    Q_PROPERTY(bool online READ online NOTIFY onlineChanged)
    Q_PROPERTY(QVariantList outbox READ outbox NOTIFY outboxChanged)
    Q_PROPERTY(QString version READ version CONSTANT)
    Q_PROPERTY(bool fixedServer READ fixedServer CONSTANT)   // in a browser: the server is the one the page came from

public:
    explicit Api(QObject *parent = nullptr);

    QString serverUrl() const { return m_serverUrl; }
    void setServerUrl(const QString &url);
    bool loggedIn() const { return !m_user.isEmpty(); }
    bool offlineSession() const { return !m_user.isEmpty() && m_token.isEmpty(); }
    QVariantMap user() const { return m_user; }
    QString party() const { return m_user.value(QStringLiteral("party")).toString(); }
    QString keyFingerprint() const { return m_fingerprint; }
    QString lastLogin() const;
    QVariantMap meta() const { return m_meta; }
    bool busy() const { return m_busy; }
    QString busyText() const { return m_busyText; }
    bool online() const { return m_online; }
    QVariantList outbox() const;
    QString version() const;
    bool fixedServer() const;

    Q_INVOKABLE void login(const QString &login, const QString &password);
    // profile: login, fullName, mobile, email, party, dealerCode, customerCode, setupCode
    Q_INVOKABLE void registerAccount(const QVariantMap &profile, const QString &password);
    // Forgotten password: registers the key of a new password; an administrator approves it.
    Q_INVOKABLE void requestPasswordReset(const QString &login, const QString &newPassword);
    Q_INVOKABLE void logout();
    Q_INVOKABLE bool can(const QString &permission) const;

    // callback(ok: bool, data: object, errorMessage: string, status: int)
    Q_INVOKABLE void call(const QString &method, const QString &path, const QVariant &body, const QJSValue &callback);
    // GET that also works without a connection: callback(ok, data, errorMessage, fromCache: bool)
    Q_INVOKABLE void get(const QString &path, const QJSValue &callback);
    // POST that is kept in the outbox when the server cannot be reached. The body must carry a
    // clientRef so that a repeated delivery does not create a second record.
    // callback(ok, data, errorMessage, queued: bool)
    Q_INVOKABLE void postOrQueue(const QString &path, const QVariantMap &body, const QString &title, const QJSValue &callback);
    Q_INVOKABLE void flushOutbox();
    Q_INVOKABLE void dropOutboxItem(const QString &clientRef);

    Q_INVOKABLE QString newUuid() const;
    Q_INVOKABLE QString nowIso() const;           // local time with UTC offset, e.g. 2026-12-18T10:30:00+05:30
    Q_INVOKABLE QString today() const;
    Q_INVOKABLE void copyText(const QString &text);
    // Lets the person choose a file (the browser's or the system's file chooser) and gives the
    // callback its name, its content as base64 and, for text files, as text.
    Q_INVOKABLE void pickFile(const QString &nameFilter, const QJSValue &callback);
    // Writes the rows as a CSV file that Excel opens: a download in the browser, a file in the Downloads folder elsewhere.
    // Returns the sentence to show the person.
    Q_INVOKABLE QString exportRows(const QString &name, const QVariantList &rows);
    // Opens a document (a page of HTML, such as a tax invoice) for printing: a new tab in the browser,
    // a file in the Downloads folder opened with the system's browser elsewhere. Returns the sentence to show.
    Q_INVOKABLE QString openDocument(const QString &fileName, const QString &html);

signals:
    void serverUrlChanged();
    void userChanged();
    void metaChanged();
    void busyChanged();
    void onlineChanged();
    void outboxChanged();
    void loginFailed(const QString &message);
    void registered(const QString &login, bool pendingApproval, const QString &keyFingerprint);
    void resetRequested(const QString &keyFingerprint);
    void sessionExpired();
    void outboxDelivered(const QString &title);
    void outboxRefused(const QString &title, const QString &message);

private:
    using Reply = std::function<void(bool ok, int status, const QJsonObject &data, const QString &error)>;
    void send(const QString &method, const QString &path, const QJsonObject &body, bool hasBody, const Reply &done);
    void setBusy(bool busy, const QString &text = {});
    void setOnline(bool online);
    void startChallenge(const QString &login);
    void finishLogin(const QString &login, const QByteArray &publicKey);
    bool unlockOffline(const QString &login);
    void resumeSession();
    void clearSession();
    QString cacheFile(const QString &path) const;
    QString outboxFile() const;
    QJsonArray readOutbox() const;
    void writeOutbox(const QJsonArray &items);
    void deliverNext();

    QNetworkAccessManager m_net;
    QString m_serverUrl;
    QByteArray m_token;          // session token (memory only)
    dcrypto::KeyPair m_keys;     // private key: in memory only while the key is being used
    QVariantMap m_user;
    QVariantMap m_meta;
    QString m_fingerprint;
    bool m_busy = false;
    QString m_busyText;
    bool m_online = true;
    bool m_delivering = false;
    bool m_resuming = false;
    QTimer m_outboxTimer;
};
