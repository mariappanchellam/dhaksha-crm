// Reads a price list from the Excel workbook (or a CSV export of it) that Dhaksha keeps:
// one row per material with HSN, Material, Material Description, Dealer Price (DP), GST Rate,
// Dealer margin (DM) or Customer Basic price, MRP, Activity Reference, hours.
// The same file is loaded into Dhaksha_Inventory; the column names are matched loosely.
#pragma once
#include <QJsonObject>
#include <QList>
#include <QString>

struct PriceRow {
    int line = 0;                 // row number in the sheet, as Excel shows it
    QString materialCode, description, hsn, activity;
    double dealerPrice = 0, gstRate = 0, marginPct = 0, mrp = -1, hours = 0;
};

struct PriceTable {
    QString sheet;                // sheet name ("" for CSV)
    int dataRows = 0;             // rows under the heading that hold anything
    QList<PriceRow> rows;         // rows that can be loaded
    QList<QJsonObject> skipped;   // {row, materialCode, reason}
};

// Throws ApiError(400) with a plain sentence when the file cannot be used at all.
PriceTable readPriceTable(const QJsonObject &body);

struct Ctx;
// The request "POST /api/price-lists/import": without "load": true it only says what the file holds;
// with it the materials are added or updated and a DRAFT price list is created.
QJsonObject importPriceList(Ctx &c);
