// Dhaksha CRM application. The same program is the Android app and the Windows / Linux desktop application.
//   dhaksha_crm --selftest <file>   loads the user interface, writes what it found to <file> and exits
//                                   (0 = the screens load and HTTPS is available). Used to test an installation.
#include <QFile>
#include <QApplication>
#include <QQmlApplicationEngine>
#include <QQuickStyle>
#include <QSslSocket>
#include <QTimer>
#include <QtQml/qqmlextensionplugin.h>

Q_IMPORT_QML_PLUGIN(DhakshaCrmPlugin)

namespace {
QStringList g_warnings;
void collect(QtMsgType type, const QMessageLogContext &, const QString &message)
{
    if (type != QtDebugMsg && type != QtInfoMsg)
        g_warnings << message;
}
} // namespace

#ifdef Q_OS_WASM
#include <emscripten.h>
#endif

int main(int argc, char *argv[])
{
#ifdef Q_OS_WASM
    // A browser without WebGL (graphics acceleration switched off or blocked, a remote desktop) cannot give Qt Quick a
    // graphics card to draw with, and the application would stop at once. It then draws by itself: slower, but it works.
    const int webgl = EM_ASM_INT({
        try { const c = document.createElement('canvas'); return (c.getContext('webgl2') || c.getContext('webgl')) ? 1 : 0; }
        catch (e) { return 0; }
    });
    if (!webgl)
        qputenv("QT_QUICK_BACKEND", "software");
#endif
    QApplication app(argc, argv);   // QApplication: the file chooser needs QtWidgets
    QCoreApplication::setOrganizationName(QStringLiteral("Dhaksha"));
    QCoreApplication::setApplicationName(QStringLiteral("DhakshaCRM"));
    QQuickStyle::setStyle(QStringLiteral("Material"));

    const QStringList arguments = app.arguments();
    const int selftest = arguments.indexOf(QStringLiteral("--selftest"));
    if (selftest >= 0)
        qInstallMessageHandler(collect);

    QQmlApplicationEngine engine;
    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed, &app,
                     [] { QCoreApplication::exit(1); }, Qt::QueuedConnection);
    engine.loadFromModule("DhakshaCrm", "Main");

#ifndef Q_OS_WASM   // the browser does the HTTPS there; there is no command line to ask for a self-test
    if (selftest >= 0) {
        QTimer::singleShot(2500, &app, [&] {
            const bool loaded = !engine.rootObjects().isEmpty();
            const bool https = QSslSocket::supportsSsl();
            // Graphics driver remarks do not count; anything about the QML screens does.
            bool screensClean = true;
            for (const QString &w : std::as_const(g_warnings))
                if (w.contains(QLatin1String("qml"), Qt::CaseInsensitive) || w.contains(QLatin1String("qrc:")))
                    screensClean = false;
            const bool ok = loaded && https && screensClean;
            QFile out(arguments.value(selftest + 1));
            if (out.open(QIODevice::WriteOnly | QIODevice::Text)) {
                out.write(ok ? "ok\n" : "failed\n");
                out.write(QStringLiteral("user interface loaded: %1\nhttps available: %2 (%3)\n")
                              .arg(loaded ? "yes" : "no", https ? "yes" : "no", QSslSocket::activeBackend()).toUtf8());
                for (const QString &w : std::as_const(g_warnings))
                    out.write(("warning: " + w + "\n").toUtf8());
            }
            QCoreApplication::exit(ok ? 0 : 1);
        });
    }
#endif
    return app.exec();
}
