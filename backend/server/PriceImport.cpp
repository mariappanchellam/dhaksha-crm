#include "PriceImport.h"
#include "ApiServer.h"
#include "XlsxReader.h"

#include <QHash>
#include <QJsonArray>
#include <QDate>
#include <QRegularExpression>
#include <QSet>
#include <cmath>

namespace {
QString normalized(const QString &text)
{
    QString h = text.toLower();
    h.remove(QRegularExpression(QStringLiteral("[^a-z0-9]")));
    return h;
}

// column name -> index, from one heading row; empty when the row is not a heading
QHash<QString, int> columns(const QStringList &header)
{
    QHash<QString, int> col;
    auto put = [&](const char *key, int i) { if (!col.contains(QLatin1String(key))) col.insert(QLatin1String(key), i); };
    for (int i = 0; i < header.size(); ++i) {
        const QString h = normalized(header.at(i));
        if (h == "material" || h == "materialcode" || h == "partno" || h == "partnumber" || h == "partcode" || h == "itemcode" || h == "code")
            put("code", i);
        else if (h == "materialdescription" || h == "description" || h == "name" || h == "partname" || h == "itemname")
            put("description", i);
        else if (h == "hsn" || h == "hsncode" || h == "controlcode")
            put("hsn", i);
        else if (h == "gstrate" || h == "gst" || h == "taxpercentage" || h == "tax")
            put("gst", i);
        else if (h.startsWith("delaerpricedp") || h.startsWith("dealerpricedp") || h == "dealerprice" || h == "dp")
            put("dealerPrice", i);                       // "Delaer" is how the workbook spells it
        else if (h.startsWith("dealermargindm") || h == "dealermargin" || h == "dm")
            put("marginAmount", i);
        else if (h == "dealermarginpct" || h == "dealermarginpercent" || h == "marginpct" || h == "marginpercent")
            put("marginPct", i);
        else if (h.startsWith("customerbasicprice"))
            put("customerBasic", i);
        else if (h.startsWith("mrp"))
            put("mrp", i);
        else if (h.startsWith("activity"))
            put("activity", i);
        else if (h == "hours" || h == "hour")
            put("hours", i);
    }
    if (!col.contains(QLatin1String("code")) || !col.contains(QLatin1String("description")))
        col.clear();
    return col;
}

QList<QStringList> parseCsv(const QString &text)
{
    QList<QStringList> rows;
    QStringList row;
    QString cell;
    bool quoted = false;
    for (int i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        if (quoted) {
            if (ch == QLatin1Char('"') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('"')) { cell += ch; ++i; }
            else if (ch == QLatin1Char('"')) quoted = false;
            else cell += ch;
        } else if (ch == QLatin1Char('"')) {
            quoted = true;
        } else if (ch == QLatin1Char(',')) {
            row << cell; cell.clear();
        } else if (ch == QLatin1Char('\n') || ch == QLatin1Char('\r')) {
            if (ch == QLatin1Char('\r') && i + 1 < text.size() && text.at(i + 1) == QLatin1Char('\n')) ++i;
            row << cell; cell.clear();
            rows << row; row.clear();
        } else {
            cell += ch;
        }
    }
    if (!cell.isEmpty() || !row.isEmpty()) { row << cell; rows << row; }
    return rows;
}

// "1,234.50", "₹ 604.41", "18%" -> number; false when the cell is not a number
bool number(const QString &cell, double *out)
{
    QString t = cell.trimmed();
    t.remove(QLatin1Char(',')).remove(QChar(0x20B9)).remove(QLatin1Char('%')).remove(QLatin1Char(' '));
    bool ok = false;
    const double v = t.toDouble(&ok);
    if (ok && std::isfinite(v))
        *out = v;
    return ok && std::isfinite(v);
}

// Excel stores a code typed as a number as "17250" or "17250.0"
QString code(const QString &cell)
{
    QString t = cell.trimmed();
    static const QRegularExpression kWhole(QStringLiteral("^(\\d+)\\.0+$"));
    const auto m = kWhole.match(t);
    return m.hasMatch() ? m.captured(1) : t;
}
} // namespace

PriceTable readPriceTable(const QJsonObject &body)
{
    QList<XlsxSheet> sheets;
    if (!body.value(QLatin1String("xlsx")).toString().isEmpty()) {
        QString error;
        sheets = readXlsx(QByteArray::fromBase64(body.value(QLatin1String("xlsx")).toString().toLatin1()), &error);
        if (sheets.isEmpty())
            fail(400, error.isEmpty() ? QStringLiteral("This is not an Excel (.xlsx) workbook.") : error);
    } else if (!body.value(QLatin1String("csv")).toString().isEmpty()) {
        QString text = body.value(QLatin1String("csv")).toString();
        if (text.startsWith(QChar(0xFEFF)))
            text.remove(0, 1);
        sheets << XlsxSheet{QString(), parseCsv(text)};
    } else {
        fail(400, QStringLiteral("Choose the price list as an Excel (.xlsx) or CSV file."));
    }

    for (const XlsxSheet &sheet : std::as_const(sheets)) {
        // the heading row is not always the first row
        for (int r = 0; r < qMin(10, int(sheet.rows.size())); ++r) {
            const QHash<QString, int> col = columns(sheet.rows.at(r));
            if (col.isEmpty())
                continue;
            if (!col.contains(QLatin1String("dealerPrice")) || !col.contains(QLatin1String("gst")))
                fail(400, QStringLiteral("The sheet needs the columns 'Dealer Price (DP)' and 'GST Rate'."));
            if (!col.contains(QLatin1String("marginAmount")) && !col.contains(QLatin1String("marginPct")) && !col.contains(QLatin1String("customerBasic")))
                fail(400, QStringLiteral("The sheet needs a 'Dealer margin (DM)' or a 'Customer Basic price' column, so the customer price can be worked out."));
            PriceTable table;
            table.sheet = sheet.name.trimmed();
            QSet<QString> seen;
            auto cell = [&](const QStringList &row, const char *key) {
                const int i = col.value(QLatin1String(key), -1);
                return i >= 0 && i < row.size() ? row.at(i).trimmed() : QString();
            };
            for (int i = r + 1; i < sheet.rows.size(); ++i) {
                const QStringList &row = sheet.rows.at(i);
                PriceRow p;
                p.line = i + 1;
                p.materialCode = code(cell(row, "code"));
                p.description = cell(row, "description").simplified();
                if (p.materialCode.isEmpty() && p.description.isEmpty())
                    continue;                              // an empty line
                ++table.dataRows;
                auto skip = [&](const QString &reason) {
                    table.skipped << QJsonObject{{"row", p.line}, {"materialCode", p.materialCode}, {"reason", reason}};
                };
                if (p.materialCode.isEmpty()) { skip(QStringLiteral("no material code")); continue; }
                if (p.description.isEmpty()) { skip(QStringLiteral("no description")); continue; }
                if (seen.contains(p.materialCode)) { skip(QStringLiteral("this material code is in the file twice; the first row is used")); continue; }
                if (!number(cell(row, "dealerPrice"), &p.dealerPrice) || p.dealerPrice <= 0) { skip(QStringLiteral("dealer price is missing or not above zero")); continue; }
                if (!number(cell(row, "gst"), &p.gstRate)) { skip(QStringLiteral("GST rate is missing")); continue; }
                if (p.gstRate > 1)
                    p.gstRate /= 100;                      // 18 -> 0.18
                if (p.gstRate < 0 || p.gstRate > 0.28) { skip(QStringLiteral("GST rate is not between 0 and 28 %")); continue; }
                double v = 0;
                if (number(cell(row, "marginPct"), &v))
                    p.marginPct = v > 1 ? v / 100 : v;
                else if (number(cell(row, "marginAmount"), &v))
                    p.marginPct = v / p.dealerPrice;
                else if (number(cell(row, "customerBasic"), &v))
                    p.marginPct = v / p.dealerPrice - 1;
                else { skip(QStringLiteral("dealer margin is missing")); continue; }
                p.marginPct = std::round(p.marginPct * 10000) / 10000;
                if (p.marginPct < 0 || p.marginPct > 5) { skip(QStringLiteral("dealer margin does not look right")); continue; }
                if (number(cell(row, "mrp"), &v) && v >= 0)
                    p.mrp = v;
                p.hsn = code(cell(row, "hsn"));
                p.activity = cell(row, "activity").simplified();
                if (number(cell(row, "hours"), &v) && v >= 0 && v < 1000)
                    p.hours = v;
                seen.insert(p.materialCode);
                table.rows << p;
            }
            return table;
        }
    }
    fail(400, QStringLiteral("No sheet with the columns 'Material' and 'Material Description' was found in this file."));
    return {};
}

QJsonObject importPriceList(Ctx &c)
{
    c.need("price.manage");
    const PriceTable table = readPriceTable(c.body);
    QStringList codes;
    for (const PriceRow &p : table.rows)
        codes << p.materialCode;
    const qint64 known = table.rows.isEmpty() ? 0 : c.db.scalar(QStringLiteral(
        "SELECT count(*) FROM components WHERE material_code = ANY(string_to_array(?, chr(31)))"), {codes.join(QChar(31))}).toLongLong();
    QJsonArray skipped, sample;
    for (int i = 0; i < qMin(50, int(table.skipped.size())); ++i)
        skipped << table.skipped.at(i);
    for (int i = 0; i < qMin(5, int(table.rows.size())); ++i) {
        const PriceRow &p = table.rows.at(i);
        sample << QJsonObject{{"materialCode", p.materialCode}, {"description", p.description}, {"dealerPrice", p.dealerPrice}, {"gstRate", p.gstRate},
                              {"dealerMarginPct", p.marginPct}, {"customerPriceInclGst", std::round(p.dealerPrice * (1 + p.marginPct) * (1 + p.gstRate) * 100) / 100}};
    }
    QJsonObject out{{"sheet", table.sheet}, {"rowsInFile", table.dataRows}, {"toLoad", table.rows.size()}, {"newMaterials", table.rows.size() - known},
                    {"knownMaterials", known}, {"skipped", table.skipped.size()}, {"skippedRows", skipped}, {"sample", sample}, {"loaded", false}};
    if (!c.body.value(QLatin1String("load")).toBool())
        return out;
    if (table.rows.isEmpty())
        fail(400, QStringLiteral("No row of this file can be loaded."));
    const QString name = c.str("name").isEmpty() ? QStringLiteral("Price list %1").arg(QDate::currentDate().toString(Qt::ISODate)) : c.str("name");
    const QDate from = c.str("effectiveFrom").isEmpty() ? QDate::currentDate() : QDate::fromString(c.str("effectiveFrom"), Qt::ISODate);
    if (!from.isValid())
        fail(400, QStringLiteral("The start date is not a date."));
    const qint64 listId = c.db.scalar(QStringLiteral("INSERT INTO price_lists (name, effective_from) VALUES (?, ?) RETURNING price_list_id"), {name, from}).toLongLong();
    QHash<QString, qint64> activities;
    for (const PriceRow &p : table.rows) {
        const qint64 componentId = c.db.scalar(QStringLiteral(
            "INSERT INTO components (material_code, description, hsn_code) VALUES (?, ?, ?)"
            " ON CONFLICT (material_code) DO UPDATE SET description = EXCLUDED.description, hsn_code = COALESCE(EXCLUDED.hsn_code, components.hsn_code)"
            " RETURNING component_id"), {p.materialCode, p.description, p.hsn.isEmpty() ? QVariant() : QVariant(p.hsn)}).toLongLong();
        qint64 activityId = 0;
        if (!p.activity.isEmpty()) {
            if (!activities.contains(p.activity))
                activities.insert(p.activity, c.db.scalar(QStringLiteral(
                    "INSERT INTO service_activities (name, std_hours) VALUES (?, ?) ON CONFLICT (name) DO UPDATE SET std_hours = EXCLUDED.std_hours RETURNING activity_id"),
                    {p.activity, p.hours}).toLongLong());
            activityId = activities.value(p.activity);
        }
        c.db.exec(QStringLiteral("INSERT INTO component_prices (price_list_id, component_id, dealer_price, gst_rate, dealer_margin_pct, mrp_excl_gst, activity_id)"
                                 " VALUES (?, ?, ?, ?, ?, ?, ?)"),
                  {listId, componentId, p.dealerPrice, p.gstRate, p.marginPct, p.mrp < 0 ? QVariant() : QVariant(p.mrp), bindId(activityId)});
    }
    const QJsonObject list = c.db.row(QStringLiteral("SELECT * FROM price_lists WHERE price_list_id = ?"), {listId});
    c.audit(QStringLiteral("IMPORT"), QStringLiteral("price_list"), listId, {},
            QJsonObject{{"name", name}, {"file", c.str("fileName")}, {"materials", table.rows.size()}, {"skipped", table.skipped.size()}});
    out.insert("loaded", true);
    out.insert("priceList", list);
    c.status = 201;
    return out;
}
