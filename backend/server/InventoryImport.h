// Carries the user accounts of a Dhaksha_Inventory server over to the CRM.
#pragma once

#include "Db.h"

#include <QTextStream>

// sqliteFile: the Inventory database (opened read-only).
// mapFile: CSV "username,party,code,roles" saying what each Inventory user becomes in the CRM:
//   party  CHENNAI | DEALER | CUSTOMER
//   code   the dealer code (DEALER) or customer code (CUSTOMER); empty for CHENNAI
//   roles  one or more role codes separated by ';'
// Users without a line in the map are listed and skipped: nobody is given access by guesswork.
// Each user keeps the same public key, so the same user name and password still sign in.
bool importInventoryUsers(Db &db, const QString &sqliteFile, const QString &mapFile, QTextStream &out);
