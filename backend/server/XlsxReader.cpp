#include "XlsxReader.h"

#include <QHash>
#include <QXmlStreamReader>

extern "C" {
#include "miniz.h"
}

namespace {

constexpr size_t kMaxEntryBytes = 64u * 1024 * 1024;   // guards against "zip bombs"
constexpr int kMaxRowsPerSheet = 20000;
constexpr int kMaxColumns = 64;

QByteArray entry(mz_zip_archive *zip, const QString &name)
{
    const int index = mz_zip_reader_locate_file(zip, name.toUtf8().constData(), nullptr, 0);
    if (index < 0)
        return {};
    mz_zip_archive_file_stat stat;
    if (!mz_zip_reader_file_stat(zip, mz_uint(index), &stat) || stat.m_uncomp_size > kMaxEntryBytes)
        return {};
    QByteArray out(qsizetype(stat.m_uncomp_size), Qt::Uninitialized);
    if (!mz_zip_reader_extract_to_mem(zip, mz_uint(index), out.data(), size_t(out.size()), 0))
        return {};
    return out;
}

// "BC12" -> zero based column index of "BC"
int columnOf(QStringView cellRef)
{
    int col = 0;
    for (const QChar c : cellRef) {
        if (!c.isLetter())
            break;
        col = col * 26 + (c.toUpper().unicode() - 'A' + 1);
    }
    return col - 1;
}

QStringList sharedStrings(const QByteArray &xml)
{
    QStringList out;
    QXmlStreamReader r(xml);
    QString current;
    bool inPhonetic = false;
    while (!r.atEnd()) {
        r.readNext();
        if (r.isStartElement()) {
            if (r.name() == QLatin1String("si"))
                current.clear();
            else if (r.name() == QLatin1String("rPh"))
                inPhonetic = true;
            else if (r.name() == QLatin1String("t") && !inPhonetic)
                current += r.readElementText();
        } else if (r.isEndElement()) {
            if (r.name() == QLatin1String("si"))
                out << current;
            else if (r.name() == QLatin1String("rPh"))
                inPhonetic = false;
        }
    }
    return out;
}

QList<QStringList> sheetRows(const QByteArray &xml, const QStringList &strings)
{
    QList<QStringList> rows;
    QXmlStreamReader r(xml);
    QStringList row;
    while (!r.atEnd() && rows.size() < kMaxRowsPerSheet) {
        r.readNext();
        if (r.isStartElement() && r.name() == QLatin1String("row")) {
            row.clear();
        } else if (r.isEndElement() && r.name() == QLatin1String("row")) {
            rows << row;
        } else if (r.isStartElement() && r.name() == QLatin1String("c")) {
            const int col = columnOf(r.attributes().value(QLatin1String("r")));
            const QString type = r.attributes().value(QLatin1String("t")).toString();
            QString value;
            // read the children of <c>: <v> (value) or <is><t> (inline string)
            while (!(r.isEndElement() && r.name() == QLatin1String("c")) && !r.atEnd()) {
                r.readNext();
                if (r.isStartElement() && (r.name() == QLatin1String("v") || r.name() == QLatin1String("t")))
                    value += r.readElementText();
            }
            if (type == QLatin1String("s"))
                value = strings.value(value.toInt());
            if (col >= 0 && col < kMaxColumns) {
                while (row.size() <= col)
                    row << QString();
                row[col] = value.trimmed();
            }
        }
    }
    return rows;
}

} // namespace

QList<XlsxSheet> readXlsx(const QByteArray &fileContent, QString *error)
{
    QList<XlsxSheet> sheets;
    mz_zip_archive zip;
    mz_zip_zero_struct(&zip);
    if (!mz_zip_reader_init_mem(&zip, fileContent.constData(), size_t(fileContent.size()), 0)) {
        *error = QStringLiteral("This is not an Excel .xlsx file. (Old .xls files: open in Excel and save as .xlsx.)");
        return sheets;
    }
    const QStringList strings = sharedStrings(entry(&zip, QStringLiteral("xl/sharedStrings.xml")));

    // relationship id -> file of the sheet
    QHash<QString, QString> targets;
    {
        QXmlStreamReader r(entry(&zip, QStringLiteral("xl/_rels/workbook.xml.rels")));
        while (!r.atEnd()) {
            r.readNext();
            if (r.isStartElement() && r.name() == QLatin1String("Relationship")) {
                QString target = r.attributes().value(QLatin1String("Target")).toString();
                target = target.startsWith(QLatin1Char('/')) ? target.mid(1) : QStringLiteral("xl/") + target;
                targets.insert(r.attributes().value(QLatin1String("Id")).toString(), target);
            }
        }
    }
    QXmlStreamReader r(entry(&zip, QStringLiteral("xl/workbook.xml")));
    while (!r.atEnd()) {
        r.readNext();
        if (r.isStartElement() && r.name() == QLatin1String("sheet")) {
            QString rid;
            for (const QXmlStreamAttribute &a : r.attributes())
                if (a.name() == QLatin1String("id"))   // r:id
                    rid = a.value().toString();
            const QByteArray xml = entry(&zip, targets.value(rid));
            if (xml.isEmpty())
                continue;
            sheets << XlsxSheet{r.attributes().value(QLatin1String("name")).toString(), sheetRows(xml, strings)};
        }
    }
    mz_zip_reader_end(&zip);
    if (sheets.isEmpty())
        *error = QStringLiteral("No sheets could be read from this Excel file.");
    return sheets;
}
