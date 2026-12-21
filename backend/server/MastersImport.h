// Loads the masters from the "CRM Basic Details" workbook: the sheets Model Types (drone models),
// SP Name (service partners = dealers, with their SAP codes), Model Details (drones and their
// customers) and Engineer Master. Sheets that are missing are skipped. Nothing that is already in
// the CRM is lost: a known dealer or engineer is left as it is; a known drone gets the model, customer,
// invoice date and warranty of a newer file, and a known customer its kind, where the file says something else.
#pragma once
#include <QJsonObject>

struct Ctx;
// Without "load": true in the request nothing is changed and the answer says what would be loaded.
QJsonObject importMasters(Ctx &c);
