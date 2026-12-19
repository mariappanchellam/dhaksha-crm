// Reads the sheets of an Excel .xlsx workbook as plain text tables.
// (.xlsx = a zip archive of XML files; unzip by the vendored miniz library.)
#pragma once
#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

struct XlsxSheet {
    QString name;
    QList<QStringList> rows;
};

// Returns the sheets in workbook order; empty list + error text when the file is not a workbook.
QList<XlsxSheet> readXlsx(const QByteArray &fileContent, QString *error);
