// crm_keytool - command-line stand-in for the client side of the public-key login.
//   crm_keytool register <login>          -> {"publicKey": "...", "proof": "...", "keyFingerprint": "..."}
//   crm_keytool login <login> <nonce>     -> {"signature": "..."}
// The password is read from the environment variable CRM_KEYTOOL_PASSWORD, or from standard
// input when that is not set. Nothing is stored and the password is never sent anywhere.
#include "crypto.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTextStream>

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    QTextStream out(stdout), err(stderr);
    const bool isRegister = args.size() == 3 && args.at(1) == QLatin1String("register");
    const bool isLogin = args.size() == 4 && args.at(1) == QLatin1String("login");
    if (!isRegister && !isLogin) {
        err << "usage: crm_keytool register <login> | crm_keytool login <login> <nonce-base64>" << Qt::endl;
        return 2;
    }
    QString password = qEnvironmentVariable("CRM_KEYTOOL_PASSWORD");
    if (password.isEmpty()) {
        err << "Password: " << Qt::flush;
        password = QTextStream(stdin).readLine();
    }
    if (password.size() < 10) {
        err << "The password must have at least 10 characters." << Qt::endl;
        return 2;
    }
    const QString login = dcrypto::normalizeUsername(args.at(2));
    dcrypto::KeyPair keys = dcrypto::deriveKeyPair(login, password);
    QJsonObject result;
    if (isRegister) {
        result = {{"publicKey", QString::fromLatin1(keys.publicKey.toBase64())},
                  {"proof", QString::fromLatin1(dcrypto::sign(keys, dcrypto::registerMessage(login, keys.publicKey)).toBase64())},
                  {"keyFingerprint", dcrypto::fingerprint(keys.publicKey)}};
    } else {
        const QByteArray nonce = QByteArray::fromBase64(args.at(3).toLatin1());
        result = {{"signature", QString::fromLatin1(dcrypto::sign(keys, dcrypto::loginMessage(login, nonce)).toBase64())}};
    }
    keys.wipe();
    out << QJsonDocument(result).toJson(QJsonDocument::Compact) << Qt::endl;
    return 0;
}
