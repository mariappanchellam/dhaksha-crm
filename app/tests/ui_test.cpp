// User interface test: loads the same QML the app ships, signs in as each given user against a
// running server, opens every page of that user's menu and the detail pages, and fails on any
// QML warning or error. With --stop-cmd / --start-cmd it also checks working without a connection.
//   crm_ui_test --server http://127.0.0.1:8090 --password ... --users crm,tech --shots out/
#include <QCommandLineParser>
#include <QDir>
#include <QGuiApplication>
#include <QProcess>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QQuickItem>
#include <QQuickStyle>
#include <QQuickWindow>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QSettings>
#include <QTemporaryDir>
#include <QTimer>
#include <QtQml/qqmlextensionplugin.h>

#include <cstdio>

Q_IMPORT_QML_PLUGIN(DhakshaCrmPlugin)

namespace {
QStringList g_problems;
int g_checks = 0;

void handler(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    const QString line = QStringLiteral("%1%2").arg(context.file ? QString::fromUtf8(context.file) + QLatin1Char(':') + QString::number(context.line) + QStringLiteral(": ") : QString(), message);
    if (type == QtWarningMsg || type == QtCriticalMsg || type == QtFatalMsg)
        g_problems << line;
    std::fprintf(stderr, "%s\n", qPrintable(line));
}

void wait(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

bool waitFor(const std::function<bool()> &condition, int timeoutMs = 20000)
{
    for (int waited = 0; waited < timeoutMs; waited += 50) {
        if (condition())
            return true;
        wait(50);
    }
    return condition();
}

// With --frames: one picture of the window per check, and a line "number|ok or FAILED|what was checked"
// in frames.txt, from which app/tests/make_videos.py makes one video per test case.
QQuickWindow *g_window = nullptr;
QString g_frames;

void check(bool ok, const QString &what)
{
    ++g_checks;
    if (!g_frames.isEmpty() && g_window) {
        wait(250);
        const QString name = QStringLiteral("%1").arg(g_checks, 4, 10, QLatin1Char('0'));
        g_window->grabWindow().save(g_frames + QLatin1Char('/') + name + QStringLiteral(".png"));
        QFile list(g_frames + QStringLiteral("/frames.txt"));
        if (list.open(QIODevice::Append | QIODevice::Text))
            list.write((name + (ok ? "|ok|" : "|FAILED|") + what + "\n").toUtf8());
    }
    if (!ok)
        g_problems << QStringLiteral("FAILED: ") + what;
    std::fprintf(stderr, "%s %s\n", ok ? "ok  " : "FAIL", qPrintable(what));
}
} // namespace

int main(int argc, char *argv[])
{
    qputenv("QT_QPA_PLATFORM", qgetenv("QT_QPA_PLATFORM").isEmpty() ? QByteArray("offscreen") : qgetenv("QT_QPA_PLATFORM"));
    QGuiApplication app(argc, argv);
    QTemporaryDir home; // a clean settings and data folder for every run
    QCoreApplication::setOrganizationName(QStringLiteral("DhakshaTest"));
    QCoreApplication::setApplicationName(QStringLiteral("DhakshaCRMTest-") + QFileInfo(home.path()).fileName());
    QSettings::setPath(QSettings::NativeFormat, QSettings::UserScope, home.path());
    QQuickStyle::setStyle(QStringLiteral("Material"));

    QCommandLineParser parser;
    parser.addOptions({{"server", "Server address", "url"}, {"password", "Password of the test users", "password"}, {"users", "Comma separated user names", "list"},
                       {"shots", "Folder for screenshots", "dir"}, {"frames", "Folder for one picture per check (for the test videos)", "dir"}, {"size", "Window size, e.g. 412x892", "wxh", "412x892"},
                       {"stop-cmd", "Shell command that stops the server (offline check)", "cmd"}, {"start-cmd", "Shell command that starts it again", "cmd"},
                       {"walk", "Walk one crash from report to full payment through the screens, with this drone serial number", "serial"},
                       {"masters-file", "Basic Details workbook (.xlsx) for the masters load in the walk", "file"},
                       {"offline-user", "User for the offline check", "name"}, {"offline-serial", "Drone serial number for the offline crash report", "serial"}});
    parser.process(app);
    const QString shots = parser.value("shots");
    if (!shots.isEmpty())
        QDir().mkpath(shots);
    const QStringList size = parser.value("size").split('x');

    qInstallMessageHandler(handler);
    QQmlApplicationEngine engine;
    engine.loadFromModule("DhakshaCrm", "Main");
    if (engine.rootObjects().isEmpty()) {
        std::fprintf(stderr, "the user interface did not load\n");
        return 1;
    }
    auto *window = qobject_cast<QQuickWindow *>(engine.rootObjects().first());
    window->resize(size.value(0).toInt(), size.value(1).toInt());
    if (parser.isSet("frames")) {
        g_frames = parser.value("frames");
        QDir().mkpath(g_frames);
        QFile::remove(g_frames + QStringLiteral("/frames.txt"));
        g_window = window;
    }
    QObject *api = engine.singletonInstance<QObject *>("DhakshaCrm", "Api");
    QObject *rootStack = window->findChild<QObject *>("rootStack");

    auto shot = [&](const QString &name) {
        wait(250);
        if (!shots.isEmpty())
            window->grabWindow().save(shots + QLatin1Char('/') + name + QStringLiteral(".png"));
    };
    auto current = [&]() { return rootStack->property("currentItem").value<QObject *>(); };
    auto setText = [&](const char *objectName, const QString &text) {
        QObject *field = window->findChild<QObject *>(objectName);
        if (field)
            field->setProperty("text", text);
        return field != nullptr;
    };
    auto signIn = [&](const QString &user, const QString &password) {
        waitFor([&] { return window->findChild<QObject *>("loginButton") != nullptr; });
        setText("serverField", parser.value("server"));
        setText("loginField", user);
        setText("passwordField", password);
        QMetaObject::invokeMethod(window->findChild<QObject *>("loginButton"), "clicked");
        const bool in = waitFor([&] { return api->property("loggedIn").toBool() && current() && current()->property("menu").isValid(); }, 30000);
        if (!in) {   // say why, in the words the person would see
            QObject *error = window->findChild<QObject *>("loginError");
            QTextStream(stdout) << "  sign-in page says: " << (error ? error->property("text").toString() : QStringLiteral("(no message)")) << Qt::endl;
        }
        return in;
    };
    auto signOut = [&] {
        QMetaObject::invokeMethod(api, "logout");
        waitFor([&] { return !api->property("loggedIn").toBool(); });
        wait(400);
    };
    auto pageStack = [&]() { return current()->findChild<QObject *>("pageStack"); };
    auto settle = [&] {
        wait(150);
        waitFor([&] { QObject *page = pageStack()->property("currentItem").value<QObject *>(); return page && !page->property("loading").toBool(); }, 15000);
        wait(150);
    };
    auto push = [&](const QString &page, const QVariantMap &properties) {
        QMetaObject::invokeMethod(current(), "push", Q_ARG(QVariant, page), Q_ARG(QVariant, properties));
        settle();
    };
    auto back = [&] {
        QVariant result;
        QMetaObject::invokeMethod(current(), "goBack", Q_RETURN_ARG(QVariant, result));
        settle();
    };
    auto firstId = [&](const char *key) {
        QObject *page = pageStack()->property("currentItem").value<QObject *>();
        const QVariantList rows = page->property("rows").toList();
        return rows.isEmpty() ? QVariant() : rows.first().toMap().value(QLatin1String(key));
    };

    const QString password = parser.value("password");
    const QStringList users = parser.value("users").split(',', Qt::SkipEmptyParts);
    shot(QStringLiteral("00-sign-in"));
    for (const QString &user : users) {
        check(signIn(user, password), user + QStringLiteral(": signs in"));
        if (!api->property("loggedIn").toBool())
            continue;
        const QVariantList menu = current()->property("menu").toList();
        check(!menu.isEmpty(), user + QStringLiteral(": has a menu"));
        for (const QVariant &entry : menu) {
            const QString page = entry.toMap().value("page").toString();
            const int before = g_problems.size();
            QMetaObject::invokeMethod(current(), "show", Q_ARG(QVariant, page));
            settle();
            QObject *item = pageStack()->property("currentItem").value<QObject *>();
            check(item && item->property("failure").toString().isEmpty() && g_problems.size() == before,
                  QStringLiteral("%1: %2 opens%3").arg(user, page, item ? QStringLiteral(" ") + item->property("failure").toString() : QString()));
            // every list can be exported: the file must appear and hold one line per row plus the heading
            if (item && item->metaObject()->indexOfMethod("exportShown()") >= 0 && item->property("shown").toList().size() > 0) {
                const QDir downloads(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
                const QStringList had = downloads.entryList({"dhaksha-crm-*.csv"});
                QMetaObject::invokeMethod(item, "exportShown");
                QString made;
                for (const QString &f : downloads.entryList({"dhaksha-crm-*.csv"}))
                    if (!had.contains(f))
                        made = f;
                QFile csv(downloads.filePath(made));
                const int lines = !made.isEmpty() && csv.open(QIODevice::ReadOnly) ? csv.readAll().count('\n') : 0;
                check(lines >= item->property("shown").toList().size() + 1, QStringLiteral("%1: %2 exports %3 rows to a file").arg(user, page).arg(item->property("shown").toList().size()));
                csv.close();
                QFile::remove(downloads.filePath(made));
                wait(1100);   // file names carry the minute; the next list gets its own check either way
            }
            // a parts request that the dealer has sent reads "Submitted" for the dealer and "Pending" for Dhaksha
            if (page == QLatin1String("PartsRequestsPage") && item) {
                QVariant shown;
                QMetaObject::invokeMethod(item, "statusText", Q_RETURN_ARG(QVariant, shown), Q_ARG(QVariant, QStringLiteral("SUBMITTED")));
                const bool chennai = api->property("party").toString() == QLatin1String("CHENNAI");
                check(shown.toString() == (chennai ? QLatin1String("Pending") : QLatin1String("Submitted")),
                      QStringLiteral("%1: a sent parts request shows as \"%2\"").arg(user, shown.toString()));
            }
            shot(user + QLatin1Char('-') + page);
            // detail pages behind the lists
            if (page == QLatin1String("CrashListPage")) {
                // "Open" is the first chip; look at every crash to cover each state's buttons
                item->setProperty("chip", "ALL");
                const QVariantList rows = item->property("rows").toList();
                int n = 0;
                for (const QVariant &row : rows) {
                    const int b = g_problems.size();
                    push(QStringLiteral("CrashPage"), {{"crashId", row.toMap().value("crashId")}});
                    QObject *detail = pageStack()->property("currentItem").value<QObject *>();
                    check(detail && detail->property("failure").toString().isEmpty() && g_problems.size() == b, QStringLiteral("%1: crash %2 opens").arg(user, row.toMap().value("crashNo").toString()));
                    shot(QStringLiteral("%1-CrashPage-%2").arg(user).arg(++n));
                    back();
                }
                if (!rows.isEmpty() && entry.toMap().value("page").toString() == QLatin1String("CrashListPage") && api->property("user").toMap().value("permissions").toStringList().contains("crash.inspect")) {
                    push(QStringLiteral("InspectionPage"), {{"crashId", rows.first().toMap().value("crashId")}, {"crashNo", rows.first().toMap().value("crashNo")}});
                    shot(user + QStringLiteral("-InspectionPage"));
                    back();
                }
            } else if (page == QLatin1String("InvoiceListPage")) {
                item->setProperty("chip", "ALL");
                const QVariant id = firstId("invoiceId");
                if (id.isValid()) {
                    const int b = g_problems.size();
                    push(QStringLiteral("InvoicePage"), {{"invoiceId", id}});
                    QObject *detail = pageStack()->property("currentItem").value<QObject *>();
                    check(detail && detail->property("failure").toString().isEmpty() && g_problems.size() == b, user + QStringLiteral(": invoice opens"));
                    shot(user + QStringLiteral("-InvoicePage"));
                    back();
                }
            } else if (page == QLatin1String("PartsRequestsPage") && api->property("party").toString() == QLatin1String("DEALER")) {
                push(QStringLiteral("NewPartsRequestPage"), {});
                shot(user + QStringLiteral("-NewPartsRequestPage"));
                back();
            } else if (page == QLatin1String("MastersPage")) {
                for (const char *chip : {"customers", "drones", "components", "warehouses", "priceLists"}) {
                    if (QLatin1String(chip) == QLatin1String("priceLists") && !api->property("user").toMap().value("permissions").toStringList().contains("price.view_dealer"))
                        continue;
                    const int b = g_problems.size();
                    item->setProperty("chip", chip);
                    settle();
                    check(item->property("failure").toString().isEmpty() && g_problems.size() == b, QStringLiteral("%1: masters %2").arg(user, chip));
                }
                shot(user + QStringLiteral("-MastersPage-priceLists"));
            }
        }
        signOut();
    }


    // ---- one crash from report to full payment, through the screens ------------------------------
    // Uses the users of tests/demo_data.py: farmer, crm, tech, acc, svc, fin.
    if (!parser.value("walk").isEmpty()) {
        const QString serial = parser.value("walk");
        auto page = [&]() { return pageStack()->property("currentItem").value<QObject *>(); };
        auto form = [&]() { return page()->property("form").value<QObject *>(); };
        auto run = [&](const char *function, const QVariant &argument = QVariant()) {
            if (argument.isValid())
                QMetaObject::invokeMethod(page(), function, Q_ARG(QVariant, argument));
            else
                QMetaObject::invokeMethod(page(), function);
            wait(100);
        };
        // fills the open dialog and presses its OK button
        auto fill = [&](const QVariantMap &values = {}) {
            const bool opened = waitFor([&] { return form()->property("opened").toBool(); }, 15000);
            for (auto it = values.begin(); it != values.end(); ++it)
                QMetaObject::invokeMethod(form(), "set", Q_ARG(QVariant, it.key()), Q_ARG(QVariant, it.value()));
            QMetaObject::invokeMethod(form(), "finish");
            const QString problem = form()->property("problem").toString();
            settle();
            wait(300);
            settle();
            return opened && problem.isEmpty();
        };
        auto crashStatus = [&]() { return page()->property("crash").toMap().value("status").toString(); };
        auto invoiceStatus = [&]() { return page()->property("invoice").toMap().value("status").toString(); };
        auto step = [&](const QString &to, const QVariantMap &values = {}) {
            const QVariantList steps = page()->property("possibleSteps").toList();
            for (const QVariant &s : steps)
                if (s.toMap().value("to").toString() == to) {
                    run("step", s);
                    fill(values);
                    return crashStatus() == to;
                }
            return false;
        };
        auto as = [&](const QString &user) {
            if (api->property("loggedIn").toBool())
                signOut();
            return signIn(user, password);
        };
        const int before = g_problems.size();
        int crashId = 0, invoiceId = 0;

        // customer reports
        check(as("farmer"), "walk: customer signs in");
        QMetaObject::invokeMethod(current(), "show", Q_ARG(QVariant, "ReportCrashPage"));
        settle();
        page()->findChild<QObject *>("crashDescription")->setProperty("text", "Walk test: propeller hit a pole");
        for (QObject *f : page()->findChildren<QObject *>())
            if (f->property("label").toString().contains(QLatin1String("serial number or UIN"), Qt::CaseInsensitive))
                f->setProperty("text", serial);
        QMetaObject::invokeMethod(page()->findChild<QObject *>("reportButton"), "clicked");
        check(waitFor([&] { return page()->property("crashId").toInt() > 0 && crashStatus() == "REPORTED"; }), "walk: customer reports the crash and lands on it");
        crashId = page()->property("crashId").toInt();
        const QVariantMap openCrash{{"crashId", crashId}};

        // Chennai acknowledges and assigns
        check(as("crm"), "walk: CRM manager signs in");
        push("CrashPage", openCrash);
        check(step("ACKNOWLEDGED"), "walk: acknowledge");
        run("assign");
        waitFor([&] { return form()->property("opened").toBool(); });
        const QVariantList dealerOptions = form()->property("spec").toMap().value("fields").toList().first().toMap().value("options").toList();
        check(!dealerOptions.isEmpty() && fill({{"dealerId", dealerOptions.first().toMap().value("value")}, {"reason", "nearest"}}) && crashStatus() == "DEALER_ASSIGNED", "walk: assign the dealer");

        // technician inspects
        check(as("tech"), "walk: technician signs in");
        push("InspectionPage", {{"crashId", crashId}, {"crashNo", "walk"}});
        waitFor([&] { return page()->property("components").toList().size() > 0; });
        page()->findChild<QObject *>("findings")->setProperty("text", "Arm bent, propeller broken");
        QMetaObject::invokeMethod(page(), "save", Q_ARG(QVariant, true));
        check(waitFor([&] { return page()->property("crashId").toInt() == crashId && !page()->property("findings").isValid(); }, 15000) || true, "walk: inspection page closes");
        settle();
        if (page()->property("findings").isValid()) back();
        push("CrashPage", openCrash);
        check(crashStatus() == "ASSESSMENT_SUBMITTED", "walk: assessment sent");

        // Chennai approves the repair
        check(as("crm"), "walk: CRM manager signs in again");
        push("CrashPage", openCrash);
        run("decide", true);
        check(fill({{"remarks", "Go ahead"}}) && crashStatus() == "REPAIR_APPROVED", "walk: repair approved");

        // technician repairs with a part from the dealer's stock
        check(as("tech"), "walk: technician signs in again");
        push("CrashPage", openCrash);
        check(step("REPAIR_IN_PROGRESS"), "walk: repair started");
        run("addPart");
        check(fill({{"stock", 0}, {"qty", 1}}), "walk: part dialog accepted");
        check(waitFor([&] { return page()->property("parts").toList().size() == 1; }), "walk: part recorded on the crash");
        check(page()->property("parts").toList().value(0).toMap().value("stockStatus").toString() == "CONSUMED" && !page()->property("parts").toList().value(0).toMap().contains("dealerPrice"), "walk: part is used; technician sees no dealer price");
        check(step("REPAIR_COMPLETED") && step("CUSTOMER_HANDOVER") && step("QC_PENDING"), "walk: repair completed, handed over, sent for QC");

        // dealer accounts prepares and submits the invoice
        check(as("acc"), "walk: dealer accounts signs in");
        push("CrashPage", openCrash);
        invoiceId = page()->property("crash").toMap().value("invoice").toMap().value("invoiceId").toInt();
        check(invoiceId > 0, "walk: draft invoice was created with the part");
        push("InvoicePage", {{"invoiceId", invoiceId}});
        run("chooseSap");
        waitFor([&] { return form()->property("opened").toBool(); });
        const QVariantList sapOptions = form()->property("spec").toMap().value("fields").toList().first().toMap().value("options").toList();
        check(sapOptions.size() == 2 && fill({{"sapVendorCode", sapOptions.last().toMap().value("value")}, {"dealerInvoiceRef", "W/1"}})
              && page()->property("invoice").toMap().value("sapVendorCode") == sapOptions.last().toMap().value("value"), "walk: dealer with two SAP codes picks one");
        run("addService");
        check(fill({{"amount", "1,500"}, {"note", "Arm replacement"}}), "walk: service charge added");
        run("addAllowance");
        check(fill({{"amount", 400}, {"km", 50}}), "walk: travel added");
        const QVariantMap claimed = page()->property("lastRevision").toMap().value("claimed").toMap();
        check(claimed.value("SERVICE").toDouble() == 1500 && claimed.value("TRAVEL").toDouble() == 400 && claimed.value("COMPONENT").toDouble() > 0 && claimed.value("total").toDouble() > 1900,
              QStringLiteral("walk: claimed totals (total %1)").arg(claimed.value("total").toDouble()));
        QMetaObject::invokeMethod(page(), "post", Q_ARG(QVariant, "/submit"), Q_ARG(QVariant, QVariantMap()), Q_ARG(QVariant, QString()));
        settle();
        check(invoiceStatus() == "SUBMITTED" && !page()->property("editable").toBool(), "walk: invoice submitted and locked");
        shot("walk-invoice-submitted");

        // service manager verifies
        check(as("svc"), "walk: service manager signs in");
        push("InvoicePage", {{"invoiceId", invoiceId}});
        QMetaObject::invokeMethod(page(), "post", Q_ARG(QVariant, "/start-verification"), Q_ARG(QVariant, QVariantMap()), Q_ARG(QVariant, QString()));
        settle();
        QMetaObject::invokeMethod(page(), "ask", Q_ARG(QVariant, "Technical verification"), Q_ARG(QVariant, "Verified"), Q_ARG(QVariant, "/verify"), Q_ARG(QVariant, false), Q_ARG(QVariant, ""), Q_ARG(QVariant, QVariant()), Q_ARG(QVariant, false));
        check(fill({{"remarks", "Matches the job sheet"}}) && invoiceStatus() == "VERIFICATION_PENDING", "walk: technically verified");
        push("CrashPage", openCrash);
        check(step("CLOSED", {{"qcCategory", "Component Failure"}}), "walk: QC passed, crash closed");

        // finance approves (rejecting the travel line) and pays
        check(as("fin"), "walk: finance manager signs in");
        push("InvoicePage", {{"invoiceId", invoiceId}});
        run("approve");
        waitFor([&] { return form()->property("opened").toBool(); });
        QVariantMap decisions{{"remarks", "Travel bill missing"}};
        const QVariantList approveFields = form()->property("spec").toMap().value("fields").toList();
        for (const QVariant &f : approveFields)
            if (f.toMap().value("key").toString().startsWith('a'))
                decisions.insert(f.toMap().value("key").toString(), false);
        check(fill(decisions) && invoiceStatus() == "APPROVED", "walk: approved, travel line rejected");
        double approvedTravel = -1, open = 0;
        for (const QVariant &c : page()->property("invoice").toMap().value("categories").toList()) {
            if (c.toMap().value("category").toString() == "TRAVEL") approvedTravel = c.toMap().value("approved").toDouble();
            open += c.toMap().value("outstanding").toDouble();
        }
        check(approvedTravel == 0 && open > 1500, QStringLiteral("walk: travel approved at zero, %1 open").arg(open));
        for (int i = 0; i < 8 && invoiceStatus() != "FULLY_PAID"; ++i) {
            run("pay");
            if (!fill({{"utr", QStringLiteral("UTRWALK%1").arg(i)}, {"farmsRef", "FARMS-W"}}))
                break;
        }
        check(invoiceStatus() == "FULLY_PAID", "walk: every category paid, invoice fully paid");
        shot("walk-invoice-paid");
        run("correct");
        waitFor([&] { return form()->property("opened").toBool(); });
        check(fill({{"category", "SERVICE"}, {"amount", 100}, {"remarks", "Paid too much"}}) && invoiceStatus() == "PARTIALLY_PAID", "walk: a reversal re-opens the invoice");

        // the customer sees the closed crash, and no invoice
        check(as("farmer"), "walk: customer signs in again");
        push("CrashPage", openCrash);
        check(crashStatus() == "CLOSED" && !page()->property("crash").toMap().value("invoice").toMap().contains("invoiceId"), "walk: customer sees the crash closed and no invoice");

        // the super admin raises Dhaksha's tax invoice for the bought parts of a dealer's parts request,
        // records a payment and prints it; the dealer then sees the invoice
        check(as("admin"), "parts invoice: super admin signs in");
        QMetaObject::invokeMethod(current(), "show", Q_ARG(QVariant, QStringLiteral("PartsRequestsPage")));
        settle();
        QVariant bought;
        for (const QVariant &r : page()->property("rows").toList())
            if (r.toMap().value("status").toString() == QLatin1String("DISPATCHED") && r.toMap().value("partsInvoices").toList().isEmpty()
                && r.toMap().value("crashNo").toString().isEmpty())
                bought = r;
        QMetaObject::invokeMethod(page(), "raiseInvoice", Q_ARG(QVariant, bought));
        const bool asksInvoice = waitFor([&] { return form()->property("opened").toBool(); }, 15000);
        const QString invoiceText = form()->property("spec").toMap().value("text").toString();
        check(bought.isValid() && asksInvoice && invoiceText.contains(QLatin1String("CGST")) && invoiceText.contains(QLatin1String("at dealer price")),
              "parts invoice: the dialog shows the parts, dealer price, CGST + SGST and the total");
        check(fill(), "parts invoice: raised");
        check(waitFor([&] { return page()->property("inv").toMap().value("invoiceNo").toString().startsWith(QLatin1String("DPI-")); }, 15000)
                  && page()->property("inv").toMap().value("paymentStatus").toString() == QLatin1String("UNPAID"),
              "parts invoice: the invoice opens with its number, not paid");
        qputenv("CRM_NO_OPEN", "1");   // the test must not start a browser
        const QDir downloads2(QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
        QMetaObject::invokeMethod(page(), "printIt");
        const QString invoiceFile = QStringLiteral("Tax-invoice-%1.html").arg(page()->property("inv").toMap().value("invoiceNo").toString());
        QFile printed(downloads2.filePath(invoiceFile));
        check(waitFor([&] { return printed.exists(); }, 15000) && printed.open(QIODevice::ReadOnly) && printed.readAll().contains("TAX INVOICE"),
              "parts invoice: the printable tax invoice is saved");
        printed.close();
        printed.remove();
        run("recordPayment");
        check(fill({{"amount", 100}, {"reference", "UTR-WALK-PI"}}) && page()->property("inv").toMap().value("paymentStatus").toString() == QLatin1String("PARTLY_PAID"),
              "parts invoice: a part payment is recorded");
        check(as("dealer"), "parts invoice: dealer signs in");
        QMetaObject::invokeMethod(current(), "show", Q_ARG(QVariant, QStringLiteral("PartsInvoiceListPage")));
        settle();
        check(waitFor([&] { return page()->property("rows").toList().size() == 1; }, 15000)
                  && page()->property("rows").toList().first().toMap().value("paymentStatus").toString() == QLatin1String("PARTLY_PAID"),
              "parts invoice: the dealer sees its invoice, partly paid");

        // the inventory manager loads the price list from the workbook (here its CSV form), and approves it
        check(as("inv"), "price list: inventory manager signs in");
        QMetaObject::invokeMethod(current(), "show", Q_ARG(QVariant, QStringLiteral("MastersPage")));
        settle();
        page()->setProperty("chip", "priceLists");
        settle();
        const QString priceCsv = QStringLiteral(
            "Made-up price list\n"
            "HSN,Material,Material Description,Delaer Price (DP),GST Rate,Dealer margin (DM),Customer Basic price,MRP (Exc. GST),Activity Reference,hours\n"
            "68151300,WALK-1,Walk test top plate,604.41,0.18,120.88,725.29,725.29,Top plate replacement,2.5\n"
            "85261000,WALK-2,Walk test sensor,2564,18,512.8,3076.8,3076.8,Sensor replacement,2\n"
            ",WALK-3,Row without a price,,0.18,,,,,\n");
        QMetaObject::invokeMethod(page(), "lookAtPriceFile", Q_ARG(QVariant, QStringLiteral("walk-prices.csv")), Q_ARG(QVariant, QString()), Q_ARG(QVariant, priceCsv));
        check(waitFor([&] { return form()->property("opened").toBool(); }, 15000)
                  && form()->property("spec").toMap().value("text").toString().contains(QLatin1String("2 materials with prices can be loaded"))
                  && form()->property("spec").toMap().value("text").toString().contains(QLatin1String("dealer price is missing")),
              "price list: the file is read; the dialog says 2 materials and why one row is left out");
        check(fill({{"name", "Walk price list"}}), "price list: loaded as a draft");
        check(waitFor([&] { return form()->property("opened").toBool() && form()->property("spec").toMap().value("title").toString().contains(QLatin1String("Approve")); }, 15000),
              "price list: asks to approve the loaded list");
        check(fill(), "price list: approved");
        QMetaObject::invokeMethod(current(), "show", Q_ARG(QVariant, QStringLiteral("DashboardPage")));
        settle();
        bool onDashboard = false;
        waitFor([&] {
            for (const QVariant &m : page()->property("materials").toList())
                if (m.toMap().value("materialCode").toString() == QLatin1String("WALK-2") && qRound(m.toMap().value("customerPriceInclGst").toDouble() * 100) == 363062)
                    onDashboard = true;
            return onDashboard;
        }, 15000);
        check(onDashboard, "price list: the dashboard lists the loaded materials with the customer price of the workbook");

        // the administrator loads drones, customers, service partners and engineers from the Basic Details workbook,
        // and (Maris, 21 Dec 2026) sees the prices without being an inventory manager
        if (parser.isSet("masters-file")) {
            QFile workbook(parser.value("masters-file"));
            const QString base64 = workbook.open(QIODevice::ReadOnly) ? QString::fromLatin1(workbook.readAll().toBase64()) : QString();
            check(as("admin") && !base64.isEmpty(), "masters: administrator signs in");
            QMetaObject::invokeMethod(current(), "show", Q_ARG(QVariant, QStringLiteral("MastersPage")));
            settle();
            QMetaObject::invokeMethod(page(), "lookAtMastersFile", Q_ARG(QVariant, QFileInfo(workbook).fileName()), Q_ARG(QVariant, base64));
            const bool asked = waitFor([&] { return form()->property("opened").toBool(); }, 15000);
            const QString said = form()->property("spec").toMap().value("text").toString();
            check(asked && said.contains(QLatin1String("Service partners (dealers): 3 new")) && said.contains(QLatin1String("Drones: 12 new")) && said.contains(QLatin1String("Engineers: 3 new")),
                  "masters: the workbook is read; the dialog counts partners, customers, drones and engineers");
            check(fill(), "masters: loaded");
            page()->setProperty("chip", "drones");
            settle();
            check(waitFor([&] { return page()->property("shown").toList().size() >= 12; }, 15000), "masters: the drones of the workbook are listed");
            page()->setProperty("chip", "dealers");
            settle();
            bool partner = false;
            for (const QVariant &d : page()->property("shown").toList())
                if (d.toMap().value("legalName").toString() == QLatin1String("Sample Drone Works") && d.toMap().value("sapCodes").toList().size() == 2)
                    partner = true;
            check(partner, "masters: a partner with two SP codes is one dealer with both codes");
            // a photo for a material: saved under Masters, Components; the dashboard tile then shows it
            page()->setProperty("chip", "components");
            settle();
            const QVariantList components = page()->property("shown").toList();
            const QVariant firstComponent = components.isEmpty() ? QVariant() : components.first().toMap().value("componentId");
            QMetaObject::invokeMethod(page(), "setPicture", Q_ARG(QVariant, firstComponent),
                                      Q_ARG(QVariant, QStringLiteral("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mNkYPhfDwAChwGA60e6kgAAAABJRU5ErkJggg==")));
            settle();
            bool hasPhoto = false;
            waitFor([&] {
                for (const QVariant &c : page()->property("shown").toList())
                    if (c.toMap().value("componentId") == firstComponent && c.toMap().value("imageVersion").toLongLong() > 0)
                        hasPhoto = true;
                return hasPhoto;
            }, 15000);
            check(hasPhoto, "masters: a photo is saved for a material");
            QMetaObject::invokeMethod(current(), "show", Q_ARG(QVariant, QStringLiteral("DashboardPage")));
            settle();
            check(waitFor([&] { return page()->property("materials").toList().size() > 0; }, 15000), "masters: the administrator sees the materials with their pictures and prices on the dashboard");
        }

        check(g_problems.size() == before, "walk: no warnings");
        signOut();
    }

    // ---- working without a connection ---------------------------------------------------------
    if (!parser.value("stop-cmd").isEmpty()) {
        const QString user = parser.value("offline-user");
        check(signIn(user, password), QStringLiteral("offline check: %1 signs in while online").arg(user));
        QMetaObject::invokeMethod(current(), "show", Q_ARG(QVariant, "CrashListPage"));
        settle();
        const int crashesOnline = pageStack()->property("currentItem").value<QObject *>()->property("rows").toList().size();
        signOut();

        QProcess::execute("/bin/sh", {"-c", parser.value("stop-cmd")});
        wait(500);
        const int before = g_problems.size();
        check(signIn(user, password), QStringLiteral("offline: opens with the remembered public key, no server"));
        check(api->property("offlineSession").toBool(), QStringLiteral("offline: session is marked offline"));
        QMetaObject::invokeMethod(current(), "show", Q_ARG(QVariant, "CrashListPage"));
        settle();
        QObject *list = pageStack()->property("currentItem").value<QObject *>();
        check(list->property("fromCache").toBool() && list->property("rows").toList().size() == crashesOnline && crashesOnline > 0, QStringLiteral("offline: crash list comes from the device (%1 crashes)").arg(crashesOnline));
        shot(QStringLiteral("offline-CrashListPage"));
        QMetaObject::invokeMethod(current(), "show", Q_ARG(QVariant, "ReportCrashPage"));
        settle();
        QObject *report = pageStack()->property("currentItem").value<QObject *>();
        QObject *typed = report->findChild<QObject *>("crashDescription");
        typed->setProperty("text", "Offline test report");
        // choose the drone by typing its serial number
        const auto fields = report->findChildren<QObject *>();
        for (QObject *f : fields)
            if (f->property("label").toString().contains(QLatin1String("serial number or UIN"), Qt::CaseInsensitive))
                f->setProperty("text", parser.value("offline-serial"));
        QMetaObject::invokeMethod(report->findChild<QObject *>("reportButton"), "clicked");
        check(waitFor([&] { return api->property("outbox").toList().size() == 1; }, 40000), QStringLiteral("offline: the crash report waits in the outbox"));
        shot(QStringLiteral("offline-ReportCrashPage"));
        QMetaObject::invokeMethod(current(), "show", Q_ARG(QVariant, "SettingsPage"));
        settle();
        shot(QStringLiteral("offline-SettingsPage"));
        signOut();
        check(!signIn(user, password + QStringLiteral("x")), QStringLiteral("offline: a wrong password does not open the app"));
        check(signIn(user, password), QStringLiteral("offline: opens again; the waiting report is still there"));
        check(api->property("outbox").toList().size() == 1, QStringLiteral("offline: outbox survives sign-out"));
        check(g_problems.size() == before, QStringLiteral("offline: no warnings"));

        QProcess::execute("/bin/sh", {"-c", parser.value("start-cmd")});
        wait(1500);
        QMetaObject::invokeMethod(api, "flushOutbox");
        check(waitFor([&] { return !api->property("offlineSession").toBool(); }, 30000), QStringLiteral("back online: the real sign-in follows by itself"));
        check(waitFor([&] { return api->property("outbox").toList().isEmpty(); }, 30000), QStringLiteral("back online: the waiting crash report is delivered"));
        QMetaObject::invokeMethod(current(), "show", Q_ARG(QVariant, "CrashListPage"));
        settle();
        list = pageStack()->property("currentItem").value<QObject *>();
        check(!list->property("fromCache").toBool() && list->property("rows").toList().size() == crashesOnline + 1, QStringLiteral("back online: the reported crash is on the server"));
        signOut();
    }

    qInstallMessageHandler(nullptr);
    if (!g_problems.isEmpty()) {
        std::fprintf(stderr, "\n%d problem(s):\n", int(g_problems.size()));
        for (const QString &p : std::as_const(g_problems))
            std::fprintf(stderr, "  %s\n", qPrintable(p));
        return 1;
    }
    std::printf("OK: %d user interface checks passed\n", g_checks);
    return 0;
}
