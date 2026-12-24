// Parts invoices: Dhaksha bills a dealer for the parts it bought on a parts request.
// Decided by Maris on 24 Dec 2026: raised by the super admin only, at dealer price plus GST, for bought
// (dealer-owned) parts only, and it is the real GST tax invoice that is sent to the dealer.
#include "ApiServer.h"

#include <QHttpServerRequest>
#include <QJsonArray>
#include <QRegularExpression>
#include <QDate>
#include <QJsonDocument>
#include <cmath>

using Method = QHttpServerRequest::Method;

namespace {
double num(const QJsonValue &v) { return v.isString() ? v.toString().toDouble() : v.toDouble(); }
double round2(double v) { return std::round(v * 100.0 + (v >= 0 ? 1e-7 : -1e-7)) / 100.0; }
QString money(double v) { return QString::number(round2(v), 'f', 2); }

bool validGstin(const QString &g)
{
    static const QRegularExpression k(QStringLiteral("^[0-9]{2}[A-Z]{5}[0-9]{4}[A-Z][0-9A-Z]Z[0-9A-Z]$"));
    return k.match(g).hasMatch();
}

// GST state codes, as printed beside "Place of supply".
QString stateName(const QString &code)
{
    static const QHash<QString, QString> k{
        {"01", "Jammu and Kashmir"}, {"02", "Himachal Pradesh"}, {"03", "Punjab"}, {"04", "Chandigarh"}, {"05", "Uttarakhand"}, {"06", "Haryana"},
        {"07", "Delhi"}, {"08", "Rajasthan"}, {"09", "Uttar Pradesh"}, {"10", "Bihar"}, {"11", "Sikkim"}, {"12", "Arunachal Pradesh"},
        {"13", "Nagaland"}, {"14", "Manipur"}, {"15", "Mizoram"}, {"16", "Tripura"}, {"17", "Meghalaya"}, {"18", "Assam"}, {"19", "West Bengal"},
        {"20", "Jharkhand"}, {"21", "Odisha"}, {"22", "Chhattisgarh"}, {"23", "Madhya Pradesh"}, {"24", "Gujarat"},
        {"26", "Dadra and Nagar Haveli and Daman and Diu"}, {"27", "Maharashtra"}, {"29", "Karnataka"}, {"30", "Goa"}, {"31", "Lakshadweep"},
        {"32", "Kerala"}, {"33", "Tamil Nadu"}, {"34", "Puducherry"}, {"35", "Andaman and Nicobar Islands"}, {"36", "Telangana"},
        {"37", "Andhra Pradesh"}, {"38", "Ladakh"}};
    return k.value(code, QStringLiteral("State %1").arg(code));
}

// 123456.78 -> "Rupees One Lakh Twenty Three Thousand Four Hundred Fifty Six and Seventy Eight Paise Only"
QString words(qint64 n)
{
    static const char *ones[] = {"", "One", "Two", "Three", "Four", "Five", "Six", "Seven", "Eight", "Nine", "Ten", "Eleven", "Twelve", "Thirteen",
                                 "Fourteen", "Fifteen", "Sixteen", "Seventeen", "Eighteen", "Nineteen"};
    static const char *tens[] = {"", "", "Twenty", "Thirty", "Forty", "Fifty", "Sixty", "Seventy", "Eighty", "Ninety"};
    if (n < 20) return QLatin1String(ones[n]);
    if (n < 100) return QLatin1String(tens[n / 10]) + (n % 10 ? QLatin1Char(' ') + QLatin1String(ones[n % 10]) : QString());
    if (n < 1000) return QLatin1String(ones[n / 100]) + QStringLiteral(" Hundred") + (n % 100 ? QLatin1Char(' ') + words(n % 100) : QString());
    if (n < 100000) return words(n / 1000) + QStringLiteral(" Thousand") + (n % 1000 ? QLatin1Char(' ') + words(n % 1000) : QString());
    if (n < 10000000) return words(n / 100000) + QStringLiteral(" Lakh") + (n % 100000 ? QLatin1Char(' ') + words(n % 100000) : QString());
    return words(n / 10000000) + QStringLiteral(" Crore") + (n % 10000000 ? QLatin1Char(' ') + words(n % 10000000) : QString());
}
QString amountInWords(double amount)
{
    const qint64 paise = qRound64(amount * 100);
    QString text = QStringLiteral("Rupees ") + (paise / 100 ? words(paise / 100) : QStringLiteral("Zero"));
    if (paise % 100)
        text += QStringLiteral(" and ") + words(paise % 100) + QStringLiteral(" Paise");
    return text + QStringLiteral(" Only");
}

const char kInvoiceSelect[] =
    "SELECT p.*, pr.request_no, d.legal_name AS dealer_name, d.dealer_code,"
    " coalesce((SELECT sum(CASE kind WHEN 'PAYMENT' THEN amount ELSE -amount END) FROM parts_invoice_payments y"
    "   WHERE y.parts_invoice_id = p.parts_invoice_id), 0) AS paid"
    " FROM parts_invoices p JOIN parts_requests pr USING (parts_request_id) JOIN dealers d ON d.dealer_id = p.dealer_id ";

// What the outside sees of one invoice row: the balance and a payment state worked out from the payments.
QJsonObject withBalance(QJsonObject inv)
{
    const double total = num(inv.value("total")), paid = num(inv.value("paid"));
    inv.insert("balance", round2(total - paid));
    inv.insert("paymentStatus", inv.value("status").toString() == QLatin1String("CANCELLED") ? QStringLiteral("CANCELLED")
                                : paid <= 0.004 ? QStringLiteral("UNPAID") : (total - paid > 0.004 ? QStringLiteral("PARTLY_PAID") : QStringLiteral("PAID")));
    return inv;
}

struct Draft {
    QJsonObject seller, buyer, request;
    QJsonArray lines, problems;
    QString placeOfSupply;
    bool interState = false;
    double taxable = 0, cgst = 0, sgst = 0, igst = 0, total = 0;
    QJsonObject json() const
    {
        return {{"request", request}, {"seller", seller}, {"buyer", buyer}, {"lines", lines}, {"problems", problems}, {"placeOfSupply", placeOfSupply},
                {"placeOfSupplyName", placeOfSupply.isEmpty() ? QString() : stateName(placeOfSupply)}, {"interState", interState},
                {"taxableTotal", round2(taxable)}, {"cgst", round2(cgst)}, {"sgst", round2(sgst)}, {"igst", round2(igst)}, {"total", round2(total)}};
    }
};

// Works out the invoice for what has been dispatched to the dealer as bought stock and is not invoiced yet.
Draft draftFor(Ctx &c, qint64 requestId)
{
    Draft d;
    d.request = found(c.db.row(QStringLiteral("SELECT pr.parts_request_id, pr.request_no, pr.dealer_id, pr.status FROM parts_requests pr WHERE pr.parts_request_id = ?"),
                               {requestId}), QStringLiteral("Parts request"));
    d.seller = c.db.row(QStringLiteral("SELECT legal_name, gstin, pan, address, phone, email, bank_name, bank_account, bank_ifsc, invoice_note FROM company_profile WHERE id = 1"));
    d.buyer = c.db.row(QStringLiteral("SELECT dealer_id, dealer_code, legal_name, gstin, address, contact_person, mobile FROM dealers WHERE dealer_id = ?"),
                       {d.request.value("dealerId").toInteger()});
    auto problem = [&](const QString &text) { d.problems.append(text); };
    const QString sellerGstin = d.seller.value("gstin").toString().trimmed().toUpper(), buyerGstin = d.buyer.value("gstin").toString().trimmed().toUpper();
    if (d.seller.value("legalName").toString().trimmed().isEmpty() || d.seller.value("address").toString().trimmed().isEmpty())
        problem(QStringLiteral("Dhaksha's name and address are not filled in yet (Parts invoices, Company details)."));
    if (!validGstin(sellerGstin))
        problem(QStringLiteral("Dhaksha's GSTIN is not filled in yet (Parts invoices, Company details)."));
    if (!validGstin(buyerGstin))
        problem(QStringLiteral("The dealer's GSTIN is missing or not a GSTIN (15 characters)."));
    if (d.buyer.value("address").toString().trimmed().isEmpty())
        problem(QStringLiteral("The dealer's address is missing."));
    if (validGstin(buyerGstin))
        d.placeOfSupply = buyerGstin.left(2);
    d.interState = validGstin(sellerGstin) && validGstin(buyerGstin) && sellerGstin.left(2) != buyerGstin.left(2);

    const QJsonArray rows = c.db.rows(QStringLiteral(
        "SELECT co.component_id, co.material_code, co.description, co.hsn_code, co.uom, s.qty - coalesce(i.qty, 0) AS qty, cp.dealer_price, cp.gst_rate"
        " FROM (SELECT component_id, sum(qty) AS qty FROM inventory_transactions"
        "        WHERE parts_request_id = ? AND txn_type = 'TRANSFER_IN' AND ownership = 'DEALER_OWNED' GROUP BY component_id) s"
        " JOIN components co USING (component_id)"
        " LEFT JOIN (SELECT l.component_id, sum(l.qty) AS qty FROM parts_invoice_lines l JOIN parts_invoices p USING (parts_invoice_id)"
        "             WHERE p.parts_request_id = ? AND p.status = 'ISSUED' GROUP BY l.component_id) i USING (component_id)"
        " LEFT JOIN component_prices cp ON cp.component_id = co.component_id AND cp.price_list_id ="
        "   (SELECT price_list_id FROM price_lists WHERE status = 'APPROVED' AND effective_from <= current_date"
        "     AND (effective_to IS NULL OR effective_to >= current_date) ORDER BY effective_from DESC, price_list_id DESC LIMIT 1)"
        " WHERE s.qty - coalesce(i.qty, 0) > 0 ORDER BY co.material_code"), {requestId, requestId});
    if (rows.isEmpty())
        problem(QStringLiteral("Nothing to invoice on this request: only parts dispatched as bought by the dealer (\"dealer owned\") are invoiced, "
                               "not consignment stock, and each part only once."));
    int lineNo = 0;
    for (const QJsonValue &v : rows) {
        QJsonObject l = v.toObject();
        const QString what = l.value("materialCode").toString() + QLatin1Char(' ') + l.value("description").toString();
        if (l.value("dealerPrice").isNull())
            problem(QStringLiteral("%1 has no price in the price list in force.").arg(what));
        if (l.value("hsnCode").toString().trimmed().isEmpty())
            problem(QStringLiteral("%1 has no HSN code.").arg(what));
        const double qty = num(l.value("qty")), price = round2(num(l.value("dealerPrice"))), rate = num(l.value("gstRate"));
        const double taxable = round2(qty * price), tax = round2(taxable * rate);
        l.insert("lineNo", ++lineNo);
        l.insert("unitPrice", price);
        l.insert("taxable", taxable);
        l.insert("tax", tax);
        l.insert("lineTotal", round2(taxable + tax));
        d.lines.append(l);
        d.taxable += taxable;
        if (d.interState) {
            d.igst += tax;
        } else {
            const double half = round2(tax / 2);   // an odd paisa goes to SGST so that the two add up to the tax
            d.cgst += half;
            d.sgst += tax - half;
        }
    }
    d.total = d.taxable + d.cgst + d.sgst + d.igst;
    return d;
}

QString esc(const QJsonValue &v) { return v.toVariant().toString().toHtmlEscaped().replace(QLatin1Char('\n'), QLatin1String("<br>")); }

// The tax invoice as one self-contained page, for printing or saving as PDF from the browser.
QString invoiceHtml(const QJsonObject &inv, const QJsonArray &lines)
{
    const QJsonObject s = inv.value("seller").toObject(), b = inv.value("buyer").toObject();
    const bool inter = inv.value("interState").toBool();
    const bool cancelled = inv.value("status").toString() == QLatin1String("CANCELLED");
    QString rows;
    for (const QJsonValue &v : lines) {
        const QJsonObject l = v.toObject();
        const double rate = num(l.value("gstRate")) * 100, tax = num(l.value("tax"));
        rows += QStringLiteral("<tr><td class=c>%1</td><td>%2<br><span class=m>%3</span></td><td class=c>%4</td><td class=r>%5 %6</td><td class=r>%7</td><td class=r>%8</td>")
                    .arg(l.value("lineNo").toInt()).arg(esc(l.value("description")), esc(l.value("materialCode")), esc(l.value("hsnCode")))
                    .arg(QString::number(num(l.value("qty")), 'g', 10), esc(l.value("uom")), money(num(l.value("unitPrice"))), money(num(l.value("taxable"))));
        if (inter)
            rows += QStringLiteral("<td class=r>%1%<br>%2</td>").arg(QString::number(rate, 'g', 4), money(tax));
        else
            rows += QStringLiteral("<td class=r>%1%<br>%2</td><td class=r>%1%<br>%3</td>").arg(QString::number(rate / 2, 'g', 4), money(round2(tax / 2)), money(tax - round2(tax / 2)));
        rows += QStringLiteral("<td class=r>%1</td></tr>").arg(money(num(l.value("lineTotal"))));
    }
    const QString pos = inv.value("placeOfSupply").toString();
    QString html = QStringLiteral(
        "<!DOCTYPE html><html lang=en><head><meta charset=utf-8><title>Tax invoice %1</title><style>"
        "body{font-family:Arial,Helvetica,sans-serif;font-size:12px;color:#111;margin:24px}h1{font-size:18px;margin:0;text-align:center;letter-spacing:.08em}"
        "table{border-collapse:collapse;width:100%}td,th{border:1px solid #444;padding:5px 6px;vertical-align:top}th{background:#eee;font-size:11px}"
        ".r{text-align:right;white-space:nowrap}.c{text-align:center}.m{color:#555;font-size:11px}.n td{border:0;padding:2px 0}.box{border:1px solid #444;padding:8px}"
        ".two{display:flex;gap:0}.two>div{flex:1;border:1px solid #444;padding:8px}.two>div+div{border-left:0}.t{font-weight:bold}"
        ".x{color:#b00;border:2px solid #b00;padding:6px;text-align:center;font-weight:bold;margin:8px 0}@media print{body{margin:8mm}.np{display:none}}"
        "</style></head><body>").arg(esc(inv.value("invoiceNo")));
    html += QStringLiteral("<p class=np style='text-align:right'><button onclick='window.print()'>Print or save as PDF</button></p><h1>TAX INVOICE</h1>");
    if (cancelled)
        html += QStringLiteral("<div class=x>CANCELLED: %1</div>").arg(esc(inv.value("cancelReason")));
    html += QStringLiteral("<div class=two><div><div class=t>%1</div>%2<br>GSTIN: <b>%3</b>%4%5%6</div>"
                           "<div><table class=n><tr><td>Invoice number</td><td class=t>%7</td></tr><tr><td>Invoice date</td><td class=t>%8</td></tr>"
                           "<tr><td>Parts request</td><td>%9</td></tr><tr><td>Place of supply</td><td>%10 (%11)</td></tr></table></div></div>")
                .arg(esc(s.value("legalName")), esc(s.value("address")), esc(s.value("gstin")),
                     s.value("pan").toString().isEmpty() ? QString() : QStringLiteral("<br>PAN: ") + esc(s.value("pan")),
                     s.value("phone").toString().isEmpty() ? QString() : QStringLiteral("<br>Phone: ") + esc(s.value("phone")),
                     s.value("email").toString().isEmpty() ? QString() : QStringLiteral("<br>E-mail: ") + esc(s.value("email")),
                     esc(inv.value("invoiceNo")), QDate::fromString(inv.value("invoiceDate").toString().left(10), Qt::ISODate).toString(QStringLiteral("dd MMM yyyy")),
                     esc(inv.value("requestNo")))
                .arg(stateName(pos), pos);
    html += QStringLiteral("<div class=box style='border-top:0'><span class=m>Billed to</span><br><span class=t>%1</span> (%2)<br>%3<br>GSTIN: <b>%4</b></div>")
                .arg(esc(b.value("legalName")), esc(b.value("dealerCode")), esc(b.value("address")), esc(b.value("gstin")));
    html += QStringLiteral("<table style='margin-top:10px'><tr><th>No.</th><th>Description of goods</th><th>HSN</th><th>Quantity</th><th>Rate (Rs.)</th><th>Taxable value</th>%1<th>Amount (Rs.)</th></tr>%2")
                .arg(inter ? QStringLiteral("<th>IGST</th>") : QStringLiteral("<th>CGST</th><th>SGST</th>"), rows);
    const int span = inter ? 7 : 8;
    auto totalRow = [&](const QString &label, double value, bool bold) {
        return QStringLiteral("<tr><td colspan=%1 class=r>%2</td><td class=r>%3</td></tr>").arg(span).arg(bold ? QStringLiteral("<b>%1</b>").arg(label) : label, bold ? QStringLiteral("<b>%1</b>").arg(money(value)) : money(value));
    };
    html += totalRow(QStringLiteral("Taxable value"), num(inv.value("taxableTotal")), false);
    if (inter) {
        html += totalRow(QStringLiteral("IGST"), num(inv.value("igst")), false);
    } else {
        html += totalRow(QStringLiteral("CGST"), num(inv.value("cgst")), false);
        html += totalRow(QStringLiteral("SGST"), num(inv.value("sgst")), false);
    }
    html += totalRow(QStringLiteral("Total (Rs.)"), num(inv.value("total")), true);
    html += QStringLiteral("</table><p><b>Amount in words:</b> %1</p>").arg(amountInWords(num(inv.value("total"))));
    if (!s.value("bankAccount").toString().isEmpty())
        html += QStringLiteral("<p><b>Bank:</b> %1, account %2, IFSC %3</p>").arg(esc(s.value("bankName")), esc(s.value("bankAccount")), esc(s.value("bankIfsc")));
    if (!s.value("invoiceNote").toString().isEmpty())
        html += QStringLiteral("<p class=m>%1</p>").arg(esc(s.value("invoiceNote")));
    html += QStringLiteral("<div style='margin-top:36px;text-align:right'>For %1<br><br><br><br>Authorised signatory</div></body></html>").arg(esc(s.value("legalName")));
    return html;
}
} // namespace

void ApiServer::registerPartsInvoiceRoutes()
{
    // ---- the seller printed on the invoice ------------------------------------------------------
    m_http.route("/api/company", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.needAny({"parts_invoice.raise", "parts_invoice.view_all"});
            return QJsonObject{{"company", c.db.row(QStringLiteral("SELECT * FROM company_profile WHERE id = 1"))}};
        });
    });
    m_http.route("/api/company", Method::Put, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.need("parts_invoice.raise");
            const QString gstin = c.str("gstin").toUpper();
            if (c.str("legalName").isEmpty() || c.str("address").isEmpty())
                fail(400, QStringLiteral("Fill in the name and the address."));
            if (!validGstin(gstin))
                fail(400, QStringLiteral("The GSTIN is not a GSTIN (15 characters, for example 33ABCDE1234F1Z5)."));
            const QJsonObject before = c.db.row(QStringLiteral("SELECT * FROM company_profile WHERE id = 1"));
            auto opt = [&](const char *key) { return c.str(key).isEmpty() ? QVariant() : QVariant(c.str(key)); };
            c.db.exec(QStringLiteral(
                "INSERT INTO company_profile (id, legal_name, gstin, pan, address, phone, email, bank_name, bank_account, bank_ifsc, invoice_note, updated_at)"
                " VALUES (1,?,?,?,?,?,?,?,?,?,?, now()) ON CONFLICT (id) DO UPDATE SET legal_name = EXCLUDED.legal_name, gstin = EXCLUDED.gstin, pan = EXCLUDED.pan,"
                " address = EXCLUDED.address, phone = EXCLUDED.phone, email = EXCLUDED.email, bank_name = EXCLUDED.bank_name, bank_account = EXCLUDED.bank_account,"
                " bank_ifsc = EXCLUDED.bank_ifsc, invoice_note = EXCLUDED.invoice_note, updated_at = now()"),
                {c.str("legalName"), gstin, opt("pan"), c.str("address"), opt("phone"), opt("email"), opt("bankName"), opt("bankAccount"), opt("bankIfsc"), opt("invoiceNote")});
            const QJsonObject after = c.db.row(QStringLiteral("SELECT * FROM company_profile WHERE id = 1"));
            c.audit(QStringLiteral("UPDATE"), QStringLiteral("company_profile"), 1, before, after);
            return QJsonObject{{"company", after}};
        });
    });

    // ---- what the invoice for a parts request would be (nothing is stored) ----------------------
    m_http.route("/api/parts-requests/<arg>/invoice-preview", Method::Get, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.need("parts_invoice.raise");
            return draftFor(c, id).json();
        });
    });
    // ---- raise it. dealerGstin / dealerAddress may be given to complete the dealer's record first.
    m_http.route("/api/parts-requests/<arg>/invoice", Method::Post, [this](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id](Ctx &c) {
            c.need("parts_invoice.raise");
            const QJsonObject pr = found(c.db.row(QStringLiteral("SELECT * FROM parts_requests WHERE parts_request_id = ? FOR UPDATE"), {id}), QStringLiteral("Parts request"));
            const qint64 dealerId = pr.value("dealerId").toInteger();
            if (!c.str("dealerGstin").isEmpty() || !c.str("dealerAddress").isEmpty()) {
                const QJsonObject before = c.db.row(QStringLiteral("SELECT gstin, address FROM dealers WHERE dealer_id = ?"), {dealerId});
                if (!c.str("dealerGstin").isEmpty() && !validGstin(c.str("dealerGstin").toUpper()))
                    fail(400, QStringLiteral("The dealer's GSTIN is not a GSTIN (15 characters, for example 33ABCDE1234F1Z5)."));
                c.db.exec(QStringLiteral("UPDATE dealers SET gstin = coalesce(?, gstin), address = coalesce(?, address), updated_at = now() WHERE dealer_id = ?"),
                          {c.str("dealerGstin").isEmpty() ? QVariant() : QVariant(c.str("dealerGstin").toUpper()),
                           c.str("dealerAddress").isEmpty() ? QVariant() : QVariant(c.str("dealerAddress")), dealerId});
                c.audit(QStringLiteral("UPDATE"), QStringLiteral("dealer"), dealerId, before, c.db.row(QStringLiteral("SELECT gstin, address FROM dealers WHERE dealer_id = ?"), {dealerId}));
            }
            const Draft d = draftFor(c, id);
            if (!d.problems.isEmpty())
                fail(409, d.problems.first().toString());
            QJsonObject buyer = d.buyer;
            buyer.insert("gstin", buyer.value("gstin").toString().trimmed().toUpper());
            QJsonObject seller = d.seller;
            seller.insert("gstin", seller.value("gstin").toString().trimmed().toUpper());
            auto text = [](const QJsonObject &o) { return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact)); };
            const QString invoiceNo = c.db.nextDocNo(QStringLiteral("DPI"));
            const qint64 invoiceId = c.db.scalar(QStringLiteral(
                "INSERT INTO parts_invoices (invoice_no, parts_request_id, dealer_id, seller, buyer, place_of_supply, inter_state, taxable_total, cgst, sgst, igst, total, created_by)"
                " VALUES (?,?,?,?::jsonb,?::jsonb,?,?,?::numeric,?::numeric,?::numeric,?::numeric,?::numeric,?) RETURNING parts_invoice_id"),
                {invoiceNo, id, dealerId, text(seller), text(buyer), d.placeOfSupply, d.interState, money(d.taxable), money(d.cgst), money(d.sgst), money(d.igst),
                 money(d.total), bindId(c.user.id)}).toLongLong();
            for (const QJsonValue &v : d.lines) {
                const QJsonObject l = v.toObject();
                c.db.exec(QStringLiteral("INSERT INTO parts_invoice_lines (parts_invoice_id, line_no, component_id, material_code, description, hsn_code, uom, qty, unit_price,"
                                         " gst_rate, taxable, tax, line_total) VALUES (?,?,?,?,?,?,?,?::numeric,?::numeric,?::numeric,?::numeric,?::numeric,?::numeric)"),
                          {invoiceId, l.value("lineNo").toInt(), l.value("componentId").toInteger(), l.value("materialCode").toString(), l.value("description").toString(),
                           l.value("hsnCode").toString().trimmed(), l.value("uom").toString(), QString::number(num(l.value("qty")), 'f', 3), money(num(l.value("unitPrice"))),
                           QString::number(num(l.value("gstRate")), 'f', 4), money(num(l.value("taxable"))), money(num(l.value("tax"))), money(num(l.value("lineTotal")))});
            }
            c.audit(QStringLiteral("CREATE"), QStringLiteral("parts_invoice"), invoiceId, {}, QJsonObject{{"invoiceNo", invoiceNo}, {"requestNo", pr.value("requestNo")}, {"total", round2(d.total)}});
            for (const char *role : {"DEALER_ADMIN", "DEALER_ACCOUNTS"})
                notifyRole(c.db, QLatin1String(role), dealerId, QStringLiteral("PARTS_INVOICE"), QStringLiteral("PARTS_INVOICE:%1:").arg(invoiceId), 0, 0,
                           QStringLiteral("Parts invoice %1").arg(invoiceNo),
                           QStringLiteral("Dhaksha has raised invoice %1 for Rs. %2 on parts request %3.").arg(invoiceNo, money(d.total), pr.value("requestNo").toString()));
            c.status = 201;
            return QJsonObject{{"partsInvoice", withBalance(c.db.row(QLatin1String(kInvoiceSelect) + QStringLiteral("WHERE p.parts_invoice_id = ?"), {invoiceId}))}};
        });
    });

    // ---- lists and one invoice. A dealer gets its own only (row-level security). ---------------
    m_http.route("/api/parts-invoices", Method::Get, [this](const QHttpServerRequest &r) {
        return api(r, [](Ctx &c) {
            c.needAny({"parts_invoice.view_all", "parts_invoice.view_own", "parts_invoice.raise"});
            const qint64 requestId = c.q("partsRequestId").toLongLong();
            QJsonArray out;
            for (const QJsonValue &v : c.db.rows(QLatin1String(kInvoiceSelect) + QStringLiteral(
                     "WHERE (?::bigint IS NULL OR p.parts_request_id = ?::bigint) ORDER BY p.parts_invoice_id DESC LIMIT 1000"), {bindId(requestId), bindId(requestId)}))
                out.append(withBalance(v.toObject()));
            return QJsonObject{{"partsInvoices", out}};
        });
    });
    auto detail = [](Ctx &c, qint64 id) {
        QJsonObject inv = withBalance(found(c.db.row(QLatin1String(kInvoiceSelect) + QStringLiteral("WHERE p.parts_invoice_id = ?"), {id}), QStringLiteral("Parts invoice")));
        inv.insert("lines", c.db.rows(QStringLiteral("SELECT * FROM parts_invoice_lines WHERE parts_invoice_id = ? ORDER BY line_no"), {id}));
        inv.insert("payments", c.db.rows(QStringLiteral("SELECT y.*, u.full_name AS created_by_name FROM parts_invoice_payments y LEFT JOIN users u ON u.user_id = y.created_by"
                                                        " WHERE y.parts_invoice_id = ? ORDER BY y.payment_id"), {id}));
        inv.insert("placeOfSupplyName", stateName(inv.value("placeOfSupply").toString()));
        inv.insert("amountInWords", amountInWords(num(inv.value("total"))));
        return inv;
    };
    m_http.route("/api/parts-invoices/<arg>", Method::Get, [this, detail](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id, detail](Ctx &c) {
            c.needAny({"parts_invoice.view_all", "parts_invoice.view_own", "parts_invoice.raise"});
            return QJsonObject{{"partsInvoice", detail(c, id)}};
        });
    });
    // The printable tax invoice, as one page of HTML (the application opens or saves it).
    m_http.route("/api/parts-invoices/<arg>/document", Method::Get, [this, detail](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id, detail](Ctx &c) {
            c.needAny({"parts_invoice.view_all", "parts_invoice.view_own", "parts_invoice.raise"});
            const QJsonObject inv = detail(c, id);
            return QJsonObject{{"fileName", QStringLiteral("Tax-invoice-%1.html").arg(inv.value("invoiceNo").toString())}, {"html", invoiceHtml(inv, inv.value("lines").toArray())}};
        });
    });

    // ---- the dealer's payment, or the reversal of one. Entries are never changed. ---------------
    m_http.route("/api/parts-invoices/<arg>/payments", Method::Post, [this, detail](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id, detail](Ctx &c) {
            c.need("parts_invoice.raise");
            const QJsonObject inv = withBalance(found(c.db.row(QLatin1String(kInvoiceSelect) + QStringLiteral("WHERE p.parts_invoice_id = ? FOR UPDATE OF p"), {id}), QStringLiteral("Parts invoice")));
            if (inv.value("status").toString() != QLatin1String("ISSUED"))
                fail(409, QStringLiteral("This invoice is cancelled."));
            const QString kind = c.str("kind").isEmpty() ? QStringLiteral("PAYMENT") : c.str("kind").toUpper();
            if (kind != QLatin1String("PAYMENT") && kind != QLatin1String("REVERSAL"))
                fail(400, QStringLiteral("Kind must be PAYMENT or REVERSAL."));
            const double amount = round2(num(c.body.value("amount")));
            if (amount <= 0)
                fail(400, QStringLiteral("Enter an amount above zero."));
            if (kind == QLatin1String("PAYMENT") && amount > num(inv.value("balance")) + 0.004)
                fail(409, QStringLiteral("That is more than is still open on this invoice (Rs. %1).").arg(money(num(inv.value("balance")))));
            if (kind == QLatin1String("REVERSAL") && amount > num(inv.value("paid")) + 0.004)
                fail(409, QStringLiteral("That is more than has been paid on this invoice (Rs. %1).").arg(money(num(inv.value("paid")))));
            if (kind == QLatin1String("REVERSAL") && c.str("remarks").isEmpty())
                fail(400, QStringLiteral("Say why the payment is reversed."));
            const QDate paidOn = c.str("paidOn").isEmpty() ? QDate::currentDate() : QDate::fromString(c.str("paidOn"), Qt::ISODate);
            if (!paidOn.isValid())
                fail(400, QStringLiteral("The payment date is not a date."));
            auto opt = [&](const char *key) { return c.str(key).isEmpty() ? QVariant() : QVariant(c.str(key)); };
            const qint64 paymentId = c.db.scalar(QStringLiteral(
                "INSERT INTO parts_invoice_payments (parts_invoice_id, dealer_id, kind, amount, paid_on, reference, mode, remarks, created_by)"
                " VALUES (?,?,?,?::numeric,?,?,?,?,?) RETURNING payment_id"),
                {id, inv.value("dealerId").toInteger(), kind, money(amount), paidOn, opt("reference"), opt("mode"), opt("remarks"), bindId(c.user.id)}).toLongLong();
            c.audit(kind == QLatin1String("PAYMENT") ? QStringLiteral("PAYMENT") : QStringLiteral("REVERSAL"), QStringLiteral("parts_invoice"), id, {},
                    QJsonObject{{"paymentId", paymentId}, {"amount", amount}, {"reference", c.str("reference")}});
            c.status = 201;
            return QJsonObject{{"partsInvoice", detail(c, id)}};
        });
    });
    // ---- cancel: only while nothing is paid. The number stays used; the parts can be invoiced again.
    m_http.route("/api/parts-invoices/<arg>/cancel", Method::Post, [this, detail](qint64 id, const QHttpServerRequest &r) {
        return api(r, [id, detail](Ctx &c) {
            c.need("parts_invoice.raise");
            const QJsonObject inv = withBalance(found(c.db.row(QLatin1String(kInvoiceSelect) + QStringLiteral("WHERE p.parts_invoice_id = ? FOR UPDATE OF p"), {id}), QStringLiteral("Parts invoice")));
            if (inv.value("status").toString() != QLatin1String("ISSUED"))
                fail(409, QStringLiteral("This invoice is already cancelled."));
            if (num(inv.value("paid")) > 0.004)
                fail(409, QStringLiteral("A payment is recorded on this invoice. Reverse the payment first."));
            if (c.str("reason").isEmpty())
                fail(400, QStringLiteral("Say why the invoice is cancelled."));
            c.db.exec(QStringLiteral("UPDATE parts_invoices SET status = 'CANCELLED', cancelled_at = now(), cancelled_by = ?, cancel_reason = ? WHERE parts_invoice_id = ?"),
                      {bindId(c.user.id), c.str("reason"), id});
            c.audit(QStringLiteral("CANCEL"), QStringLiteral("parts_invoice"), id, {}, {}, c.str("reason"));
            return QJsonObject{{"partsInvoice", detail(c, id)}};
        });
    });
}
