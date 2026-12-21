// Dhaksha CRM - server executable.
#include "ApiServer.h"
#include "Db.h"
#include "FirstBatch.h"
#include "InventoryImport.h"
#include "crypto.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTextStream>

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("dhaksha-crm-server"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral(
        "Dhaksha dealer CRM server.\n\n"
        "Secrets are never given on the command line or kept in a file in the repository:\n"
        "  CRM_DB_PASSWORD   database password (or use --db-password-file)\n"
        "  CRM_SETUP_CODE    one-time code for creating the first super admin (optional;\n"
        "                    a random code is printed at start-up when none is set)"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addOptions({
        {{"p", "port"}, "Port to listen on (default 8080).", "port", "8080"},
        {{"a", "address"}, "Address to listen on (default 0.0.0.0).", "address", "0.0.0.0"},
        {"db-host", "PostgreSQL host (default 127.0.0.1).", "host", "127.0.0.1"},
        {"db-port", "PostgreSQL port (default 5432).", "port", "5432"},
        {"db-name", "Database name (default crm).", "name", "crm"},
        {"db-user", "Database role of the API (default crm_api). Must not own the tables.", "user", "crm_api"},
        {"db-password-file", "File holding the database password (for example a mounted secret).", "file"},
        {"db-sslmode", "PostgreSQL sslmode, for example 'require' for Amazon RDS.", "mode"},
        {{"w", "web-root"}, "Folder with a web client to serve (optional).", "dir"},
        {"cert", "TLS certificate chain in PEM format (enables HTTPS).", "file"},
        {"key", "TLS private key in PEM format.", "file"},
        {"origin", "Allowed CORS origin (default *).", "origin", "*"},
        {"auth-rate-limit", "Sign-in and sign-up attempts allowed per address per minute (default 30).", "count", "30"},
        {"import-inventory-users", "Carry user accounts over from a Dhaksha_Inventory SQLite database, then exit. Needs --user-map.", "file"},
        {"user-map", "CSV 'username,party,code,roles' for --import-inventory-users.", "file"},
        {"import-inventory-images", "Copy the uploaded part pictures of a Dhaksha_Inventory SQLite database to the CRM materials with the same material code, then exit.", "file"},
        {"replace-images", "With --import-inventory-images: also replace pictures that CRM materials already have."},
        {"load-first-batch", "Load the workbooks of the package (basic-details.xlsx, price-list.xlsx in this folder) unless they were loaded before, then exit.", "dir"},
    });
    parser.process(app);

    QTextStream out(stdout);
    DbOptions dbOptions;
    dbOptions.host = parser.value("db-host");
    dbOptions.port = parser.value("db-port").toInt();
    dbOptions.database = parser.value("db-name");
    dbOptions.user = parser.value("db-user");
    dbOptions.sslMode = parser.value("db-sslmode");
    dbOptions.password = qEnvironmentVariable("CRM_DB_PASSWORD");
    if (parser.isSet("db-password-file")) {
        QFile f(parser.value("db-password-file"));
        if (!f.open(QIODevice::ReadOnly)) {
            out << "Cannot read " << parser.value("db-password-file") << Qt::endl;
            return 1;
        }
        dbOptions.password = QString::fromUtf8(f.readAll()).trimmed();
    }

    Db db;
    QString error;
    if (!db.open(dbOptions, &error)) {
        out << "Cannot connect to the database: " << error << Qt::endl;
        return 1;
    }
    if (!db.checkRole(&error)) {
        out << error << Qt::endl;
        return 1;
    }

    if (parser.isSet("load-first-batch"))
        return loadFirstBatch(db, parser.value("load-first-batch"), out) ? 0 : 1;
    if (parser.isSet("import-inventory-images"))
        return importInventoryImages(db, parser.value("import-inventory-images"), parser.isSet("replace-images"), out) ? 0 : 1;
    if (parser.isSet("import-inventory-users")) {
        if (!parser.isSet("user-map")) {
            out << "--import-inventory-users needs --user-map (which CRM party and roles each user gets)." << Qt::endl;
            return 1;
        }
        return importInventoryUsers(db, parser.value("import-inventory-users"), parser.value("user-map"), out) ? 0 : 1;
    }

    ServerOptions options;
    options.port = parser.value("port").toUShort();
    options.address = parser.value("address");
    options.webRoot = parser.isSet("web-root") ? QDir(parser.value("web-root")).absolutePath() : QString();
    options.certFile = parser.value("cert");
    options.keyFile = parser.value("key");
    options.allowedOrigin = parser.value("origin");
    options.authAttemptsPerMinute = qMax(1, parser.value("auth-rate-limit").toInt());

    bool needsAdmin = false;
    try {
        db.begin();
        needsAdmin = !db.scalar(QStringLiteral("SELECT EXISTS (SELECT 1 FROM users u JOIN user_roles r USING (user_id)"
                                               " WHERE r.role_code = 'SUPER_ADMIN' AND u.status = 'ACTIVE')")).toBool();
        db.commit();
    } catch (const ApiError &e) {
        db.rollback();
        out << e.message << Qt::endl;
        return 1;
    }
    if (needsAdmin) {
        options.setupCode = qEnvironmentVariable("CRM_SETUP_CODE");
        if (options.setupCode.isEmpty())
            options.setupCode = QString::fromLatin1(dcrypto::randomBytes(12).toBase64(QByteArray::Base64UrlEncoding));
    }

    ApiServer server(&db, options);
    if (!server.start(&error)) {
        out << error << Qt::endl;
        return 1;
    }
    const QString scheme = options.certFile.isEmpty() ? QStringLiteral("http") : QStringLiteral("https");
    out << "Dhaksha CRM server running on " << scheme << "://" << options.address << ":" << options.port << Qt::endl;
    out << "  database : " << dbOptions.user << "@" << dbOptions.host << ":" << dbOptions.port << "/" << dbOptions.database << Qt::endl;
    if (needsAdmin && qEnvironmentVariableIsEmpty("CRM_SETUP_CODE"))
        out << "\n  No super admin exists yet. Register the first one with this one-time setup code\n"
               "  (it stops working as soon as a super admin exists, and changes at every start):\n\n      "
            << options.setupCode << "\n" << Qt::endl;
    else if (needsAdmin)
        out << "  No super admin exists yet: register the first one with the code in CRM_SETUP_CODE." << Qt::endl;
    if (options.certFile.isEmpty())
        out << "  NOTE: running without TLS. Put HTTPS in front of this server before using it on the internet." << Qt::endl;
    return app.exec();
}
