// The workbooks that come with the server package ("first batch"): the CRM Basic Details workbook
// and the price list workbook, loaded without anybody signing in.
#pragma once

#include "Db.h"

#include <QTextStream>

// dir holds basic-details.xlsx and/or price-list.xlsx. Each file is loaded once: its checksum is
// recorded, so running this again does nothing until a newer package brings a different file.
// The price list is approved at once and becomes the list in force. Returns false on an error
// (nothing of that file is then kept).
bool loadFirstBatch(Db &db, const QString &dir, QTextStream &out);
