#!/usr/bin/env python3
"""
Dhaksha CRM - Excel import and validation (Phase 1).

Reads the three Dhaksha workbooks, either the original .xlsx files or the
tab-separated text exports ("## Sheet: <name>" blocks), normalises them into
staging CSV files that match the proposed PostgreSQL schema, and writes a
validation report (missing data, conflicting data, formula checks).

Nothing is written to any database. Load the staging CSVs with
load_staging.sql after the report has been reviewed.

Usage:
    python3 dhaksha_import.py \
        --customer-price Customer_Price.xlsx \
        --crm-basic New_CRM_Basic_Details.xlsx \
        --service-flow CRM_Service_Invoice_Work_Flow.xlsx \
        --out ./out [--as-of 2026-12-18] [--margin-min 0.20 --margin-max 0.20]

Exit code: 0 = no ERROR findings, 1 = at least one ERROR finding,
2 = input could not be read.
"""
import argparse
import csv
import datetime as dt
import os
import re
import sys
from collections import Counter, defaultdict

TOL = 0.01  # rupees; tolerance for formula checks

# --------------------------------------------------------------------------
# Loading
# --------------------------------------------------------------------------

def _cell_to_str(v):
    if v is None:
        return ""
    if isinstance(v, dt.datetime):
        return v.date().isoformat() if v.time() == dt.time(0) else v.isoformat(sep=" ")
    if isinstance(v, dt.date):
        return v.isoformat()
    if isinstance(v, float) and v.is_integer() and abs(v) < 1e15:
        return str(int(v))
    return str(v)


def load_xlsx(path):
    """Return {sheet: [(excel_row_number, [cells...]), ...]} with cached values."""
    import openpyxl  # imported here so text exports work without openpyxl
    wb = openpyxl.load_workbook(path, data_only=True, read_only=True)
    out = {}
    for ws in wb.worksheets:
        rows = []
        for i, row in enumerate(ws.iter_rows(values_only=True), start=1):
            cells = [_cell_to_str(c) for c in row]
            while cells and cells[-1] == "":
                cells.pop()
            if cells:
                rows.append((i, cells))
        out[ws.title] = rows
    return out


def load_text_export(path):
    """Parse the '## Sheet: name' tab-separated export. Row numbers are line
    positions inside the sheet block (blank rows dropped by the exporter), so
    they are approximate Excel rows."""
    out, name, n = {}, None, 0
    with open(path, encoding="utf-8") as fh:
        for line in fh:
            line = line.rstrip("\n")
            m = re.match(r"^## Sheet: (.*)$", line)
            if m:
                name, n = m.group(1).strip(), 0
                out[name] = []
                continue
            if name is None or line.startswith("... (the sheet also has"):
                continue
            n += 1
            cells = line.split("\t")
            while cells and cells[-1] == "":
                cells.pop()
            if any(c.strip() for c in cells):
                out[name].append((n, cells))
    return out


def load_any(path):
    if path.lower().endswith((".xlsx", ".xlsm")):
        return load_xlsx(path), "xlsx"
    return load_text_export(path), "text"


# --------------------------------------------------------------------------
# Findings
# --------------------------------------------------------------------------

class Findings:
    def __init__(self):
        self.rows = []

    def add(self, severity, kind, workbook, sheet, row, field, value, issue, action):
        self.rows.append(dict(severity=severity, kind=kind, workbook=workbook,
                              sheet=sheet, row=row, field=field,
                              value=str(value)[:120], issue=issue, action=action))

    def count(self, severity):
        return sum(1 for r in self.rows if r["severity"] == severity)


def norm(s):
    return re.sub(r"\s+", " ", (s or "").strip())


def key(s):
    return re.sub(r"[^a-z0-9]", "", (s or "").lower())


def to_float(s):
    s = (s or "").strip().replace(",", "")
    if s.endswith("%"):
        return float(s[:-1]) / 100.0
    return float(s)


def parse_date(s):
    s = (s or "").strip()
    for fmt in ("%Y-%m-%d", "%d.%m.%Y", "%d-%m-%Y", "%d/%m/%Y", "%Y-%m-%d %H:%M:%S"):
        try:
            return dt.datetime.strptime(s, fmt).date()
        except ValueError:
            pass
    return None


def find_sheet(book, *names):
    lower = {k.strip().lower(): k for k in book}
    for n in names:
        if n.lower() in lower:
            return lower[n.lower()]
    return None


def header_index(cells):
    """Map header text -> list of column indexes (repeated names kept)."""
    idx = defaultdict(list)
    for i, c in enumerate(cells):
        idx[norm(c).lower()].append(i)
    return idx


def check_repeated_headers(f, wb, sheet, row, cells):
    c = Counter(norm(x).lower() for x in cells if norm(x))
    for h, n in c.items():
        if n > 1:
            f.add("WARN", "conflict", wb, sheet, row, h, n,
                  f"Column name '{h}' is used {n} times", "Rename the columns so each has one meaning before import")


# --------------------------------------------------------------------------
# Workbook 3: Customer Price
# --------------------------------------------------------------------------

PRICE_COLS = {
    "hsn": ["hsn"],
    "desc": ["material description"],
    "material": ["material"],
    "dp": ["delaer price (dp)", "dealer price (dp)"],
    "gst_rate": ["gst rate"],
    "gst_amt": ["gst amount"],
    "dp_incl": ["dealer price (incl. gst)"],
    "dm": ["dealer margin (dm)"],
    "cust_basic": ["customer basic price"],
    "gst_cust": ["gst on (dp+dm)"],
    "cust_incl": ["customer sale price (inc. gst)"],
    "mrp": ["mrp (exc. gst) (jan'26)", "mrp (exc. gst)"],
    "activity": ["activity reference"],
    "hours": ["hours"],
    "sloc": ["s/location"],
}


def parse_price_list(book, f, cfg, wbname):
    sheet = find_sheet(book, "Price List")
    comps, prices, activities = [], [], {}
    if not sheet:
        f.add("ERROR", "missing", wbname, "Price List", "", "", "", "Sheet 'Price List' not found", "Check the workbook")
        return comps, prices, activities
    rows = book[sheet]
    hdr_row, hdr = None, None
    for rn, cells in rows:
        low = [norm(c).lower() for c in cells]
        if "material" in low and "hsn" in low:
            hdr_row, hdr = rn, cells
            break
    if hdr is None:
        f.add("ERROR", "missing", wbname, sheet, "", "", "", "Header row not found", "Check the sheet layout")
        return comps, prices, activities
    check_repeated_headers(f, wbname, sheet, hdr_row, hdr)
    hi = header_index(hdr)
    col = {}
    for k, names in PRICE_COLS.items():
        for n in names:
            if n in hi:
                col[k] = hi[n][0]
                break
        if k not in col and k not in ("activity", "hours", "sloc"):
            f.add("ERROR", "missing", wbname, sheet, hdr_row, k, "", f"Column for '{k}' not found", "Check header names")
    seen = {}
    margins = Counter()
    for rn, cells in rows:
        if rn <= hdr_row:
            continue
        get = lambda k: norm(cells[col[k]]) if k in col and col[k] < len(cells) else ""
        mat = get("material")
        if not mat:
            continue
        if not re.fullmatch(r"\d+", mat):
            f.add("WARN", "conflict", wbname, sheet, rn, "Material", mat, "Material code is not numeric", "Confirm the SAP material code")
        desc = get("desc")
        # both description columns
        descs = [norm(cells[i]) for i in hi.get("material description", []) if i < len(cells)]
        if len(set(d.lower() for d in descs)) > 1:
            f.add("WARN", "conflict", wbname, sheet, rn, "Material Description", " | ".join(descs),
                  "The two description columns differ", "Keep one description")
        if mat in seen:
            f.add("ERROR", "conflict", wbname, sheet, rn, "Material", mat,
                  f"Duplicate material code (also row {seen[mat]})", "Keep one price row per material per price version")
            continue
        seen[mat] = rn
        hsn = get("hsn")
        if not re.fullmatch(r"\d{8}", hsn):
            f.add("WARN", "conflict", wbname, sheet, rn, "HSN", hsn, "HSN is not 8 digits", "Finance to confirm the HSN")
        try:
            dp = to_float(get("dp")); r = to_float(get("gst_rate")); dm = to_float(get("dm"))
            cb = to_float(get("cust_basic"))
        except ValueError:
            f.add("ERROR", "missing", wbname, sheet, rn, "price", get("dp"), "Price fields are not numeric", "Fill the prices")
            continue
        checks = [
            ("GST amount", get("gst_amt"), dp * r),
            ("Dealer Price (Incl. GST)", get("dp_incl"), dp * (1 + r)),
            ("Customer Basic price", get("cust_basic"), dp + dm),
            ("GST on (DP+DM)", get("gst_cust"), cb * r),
            ("Customer Sale Price (Inc. GST)", get("cust_incl"), cb * (1 + r)),
            ("MRP (Exc. GST)", get("mrp"), cb),
        ]
        for name, raw, expect in checks:
            if raw == "":
                f.add("WARN", "missing", wbname, sheet, rn, name, "", "Value missing", "Recalculate")
                continue
            try:
                v = to_float(raw)
            except ValueError:
                continue
            if abs(v - expect) > TOL:
                f.add("ERROR", "conflict", wbname, sheet, rn, name, f"{v:.2f} (expected {expect:.2f})",
                      f"Formula result does not match the rule used by the other rows ({mat} {desc})",
                      "Correct the cell formula in the original workbook")
        mpct = round(dm / dp, 4) if dp else None
        margins[mpct] += 1
        if mpct is not None and not (cfg.margin_min - 1e-9 <= mpct <= cfg.margin_max + 1e-9):
            f.add("INFO", "conflict", wbname, sheet, rn, "Dealer margin (DM)", f"{mpct:.0%}",
                  f"Margin differs from the usual {cfg.margin_min:.0%}" if cfg.margin_min == cfg.margin_max else f"Margin outside {cfg.margin_min:.0%}-{cfg.margin_max:.0%}", "Kept as in the price list; confirm it is intended")
        if r not in (0.05, 0.18, 0.12, 0.28, 0.0):
            f.add("WARN", "conflict", wbname, sheet, rn, "GST Rate", get("gst_rate"), "Unusual GST rate", "Finance to confirm")
        act, hrs = get("activity"), get("hours")
        if act in ("", "0"):
            f.add("INFO", "missing", wbname, sheet, rn, "Activity Reference", act,
                  "No repair activity or standard hours for this part", "Service team to add the activity and hours")
            act = ""
        else:
            prev = activities.get(act.lower())
            if prev and prev["std_hours"] != hrs:
                f.add("WARN", "conflict", wbname, sheet, rn, "hours", hrs,
                      f"Activity '{act}' has {prev['std_hours']} hours elsewhere", "Use one standard time per activity")
            activities.setdefault(act.lower(), dict(activity_name=act, std_hours=hrs))
        sloc = get("sloc")
        if not sloc:
            f.add("INFO", "missing", wbname, sheet, rn, "S/Location", "", "Storage location missing", "Fill (DSRV in all other rows)")
        comps.append(dict(material_code=mat, description=desc, hsn_code=hsn, uom="", source=f"{wbname}:{sheet}:{rn}"))
        prices.append(dict(material_code=mat, gst_rate=f"{r:.4f}", dealer_price=f"{dp:.4f}",
                           dealer_margin_pct=f"{mpct:.4f}" if mpct is not None else "",
                           dealer_margin_amt=f"{dm:.4f}", customer_basic_price=f"{cb:.4f}",
                           customer_price_incl_gst=f"{cb * (1 + r):.4f}", mrp_excl_gst=get("mrp"),
                           procurement_cost="", activity_name=act, std_hours=hrs if act else "",
                           storage_location=sloc, source_row=rn))
    f.add("INFO", "summary", wbname, sheet, "", "Dealer margin", dict(margins),
          "Distribution of DM / DP across all rows", "")
    f.add("WARN", "missing", wbname, sheet, "", "Procurement cost", "",
          "No Dhaksha procurement (purchase) cost column in the price list", "Finance to supply it, or confirm it stays outside the CRM")
    f.add("WARN", "missing", wbname, sheet, "", "Labour rate", "",
          "Activities have standard hours but no rupee rate per hour or per activity", "Service team to supply the service charge rates")
    return comps, prices, activities


def parse_child_parts(book, f, wbname):
    sheet = find_sheet(book, "Child Parts")
    kits = []
    if not sheet:
        return kits
    current = None
    for rn, cells in book[sheet]:
        c = [norm(x) for x in cells] + [""] * 11
        if c[0].upper().startswith("SI.NO"):
            current = None
            continue
        if c[0].isdigit():
            if c[0] == "1":
                current = dict(kit=c[6] or f"kit@{rn}", kit_code=c[5], cost_centre=c[9], plant=c[10])
                if not c[5]:
                    f.add("WARN", "missing", wbname, sheet, rn, "CONVERTED MATERIAL", c[6],
                          "Assembled kit has no material code", "Create or supply the SAP code for this kit")
            if current:
                kits.append(dict(kit_name=current["kit"], kit_code=current["kit_code"], child_code=c[1],
                                 child_description=c[2], qty=c[3], uom=c[4],
                                 cost_centre=current["cost_centre"], plant=current["plant"], source_row=rn))
    return kits


# --------------------------------------------------------------------------
# Workbook 1: CRM Basic Details
# --------------------------------------------------------------------------

def parse_model_details(book, f, cfg, wbname):
    sheet = find_sheet(book, "Model Details")
    drones, customers = [], {}
    if not sheet:
        f.add("ERROR", "missing", wbname, "Model Details", "", "", "", "Sheet not found", "")
        return drones, customers
    rows = book[sheet]
    hdr_rn, hdr = rows[0]
    check_repeated_headers(f, wbname, sheet, hdr_rn, hdr)
    hi = header_index(hdr)
    g = lambda cells, name, n=0: norm(cells[hi[name][n]]) if name in hi and len(hi[name]) > n and hi[name][n] < len(cells) else ""
    seen_uin, seen_serial = {}, {}
    rule_deltas = Counter()
    for rn, cells in rows[1:]:
        uin, serial = g(cells, "uin"), g(cells, "serial number")
        ctype, cname = g(cells, "customer"), g(cells, "customer name")
        inv, model = parse_date(g(cells, "invoice date")), g(cells, "model")
        exp = parse_date(g(cells, "warranty expiry"))
        wy1, wy2 = g(cells, "warranty years", 0), g(cells, "warranty years", 1)
        status = g(cells, "warranty status")
        if uin in seen_uin and serial == seen_serial.get(uin):
            f.add("ERROR", "conflict", wbname, sheet, rn, "UIN", uin, f"Duplicate drone row (same as row {seen_uin[uin]})",
                  "Remove the duplicate or give each unit its real UIN and serial")
            continue
        if uin in seen_uin:
            f.add("ERROR", "conflict", wbname, sheet, rn, "UIN", uin, "UIN used by two different serials", "Correct the UIN")
        if serial in seen_serial.values() and uin not in seen_uin:
            f.add("ERROR", "conflict", wbname, sheet, rn, "Serial Number", serial, "Serial used twice", "Correct the serial")
        seen_uin[uin] = rn
        seen_serial[uin] = serial
        if uin == serial:
            f.add("WARN", "missing", wbname, sheet, rn, "UIN", uin, "UIN and serial are the same placeholder text",
                  "Supply the real UIN and serial for this unit")
        elif not re.fullmatch(r"U[A-Z0-9]{8,14}", uin):
            f.add("INFO", "conflict", wbname, sheet, rn, "UIN", uin, "UIN does not follow the UA00xxxxxTC / UB....TC pattern", "Check")
        if wy1 != wy2:
            f.add("WARN", "conflict", wbname, sheet, rn, "Warranty Years", f"{wy1} vs {wy2}", "The two Warranty Years columns differ", "Keep one")
        if inv and exp:
            delta = (exp - inv).days
            rule_deltas[delta] += 1
            if delta != 366:
                f.add("WARN", "conflict", wbname, sheet, rn, "Warranty Expiry", exp.isoformat(),
                      f"Expiry is invoice date + {delta} days; all other rows use + 366 days", "Confirm the warranty rule")
            live = "In Warranty" if exp >= cfg.as_of else "Out Of Warranty"
            if status and status.lower() != live.lower():
                f.add("WARN", "conflict", wbname, sheet, rn, "Warranty Status", status,
                      f"Stored status is out of date: expiry {exp.isoformat()} vs as-of {cfg.as_of.isoformat()} gives '{live}'",
                      "Compute warranty status in the CRM, do not store it")
            m = re.search(r"(\d{2})(\d{4})$", serial)
            if m and inv.year - (2000 + int(m.group(1))) >= 2:
                f.add("INFO", "conflict", wbname, sheet, rn, "Invoice Date", inv.isoformat(),
                      f"Serial year 20{m.group(1)} is {inv.year - 2000 - int(m.group(1))} years before the invoice date",
                      "Confirm whether warranty starts at sale or at manufacture")
        else:
            f.add("ERROR", "missing", wbname, sheet, rn, "Invoice Date/Expiry", "", "Date missing or unreadable", "Fill the dates")
        ck = key(cname)
        if ck not in customers:
            customers[ck] = dict(customer_code="", customer_type=ctype, customer_name=cname, source_row=rn)
        elif customers[ck]["customer_type"] != ctype:
            f.add("WARN", "conflict", wbname, sheet, rn, "Customer", ctype,
                  f"'{cname}' also appears with type '{customers[ck]['customer_type']}'", "Decide one customer type, or split into two customers")
        if cname != cname.strip() or "  " in g(cells, "customer name"):
            pass
        drones.append(dict(uin=uin, serial_no=serial, model_code=model, customer_type=ctype, customer_name=cname,
                           invoice_date=inv.isoformat() if inv else "", warranty_years=wy1,
                           warranty_expiry=exp.isoformat() if exp else "", warranty_status_in_sheet=status, source_row=rn))
    f.add("INFO", "summary", wbname, sheet, "", "Warranty Expiry - Invoice Date (days)", dict(rule_deltas),
          "Excel seems to use invoice date + 366 days, so expiry is the anniversary + 1 day unless 29 February falls in between", "Confirm the rule")
    for i, c in enumerate(sorted(customers.values(), key=lambda x: (x["customer_type"], x["customer_name"])), 1):
        c["customer_code"] = f"CUST-{i:04d}"
    return drones, customers


def parse_bom(book, f, wbname, price_codes, price_desc):
    sheet = None
    for s in book:
        if s.lower().startswith("bom"):
            sheet = s
    lines = []
    if not sheet:
        return lines
    model = sheet.split(None, 1)[1] if " " in sheet else ""
    for rn, cells in book[sheet][1:]:
        c = [norm(x) for x in cells] + [""] * 6
        if not c[0].isdigit():
            continue
        if c[4] in ("0", "") and c[5] == "":
            continue  # assembly-level closing marker rows (qty 0, no UoM)
        code = c[2]
        lines.append(dict(model_code=model, line_no=c[0], level=c[1], material_code=code, description=c[3], qty=c[4], uom=c[5]))
        if code not in price_codes:
            f.add("WARN", "missing", wbname, sheet, rn, "Component number", f"{code} {c[3]}",
                  "BOM item has no price in Customer_Price", "Add a price, or mark it as not sold as a spare")
        elif key(c[3]) != key(price_desc.get(code, "")):
            tok = lambda t: {w for w in re.findall(r"[a-z]{3,}|\d+", t.lower())}
            sev = "INFO" if tok(c[3]) & tok(price_desc[code]) else "ERROR"
            f.add(sev, "conflict", wbname, sheet, rn, "Object description", f"{code}: BOM '{c[3]}' vs price list '{price_desc[code]}'",
                  "Description differs between BOM and price list", "Keep one master description per material code")
    return lines


def parse_simple(book, name):
    s = find_sheet(book, name)
    return (s, book[s]) if s else (None, [])


def parse_model_types(book, f, wbname):
    s, rows = parse_simple(book, "Model Types")
    out = []
    if not s:
        return out
    check_repeated_headers(f, wbname, s, rows[0][0], rows[0][1])
    seen = defaultdict(list)
    for rn, cells in rows[1:]:
        c = [norm(x) for x in cells] + [""] * 3
        out.append(dict(segment=c[0], model_code=c[1], model_name=c[2]))
        seen[c[1]].append(c[2])
    for k, v in seen.items():
        if len(v) > 1:
            f.add("WARN", "conflict", wbname, s, "", "Model Type", k, f"Code used for {len(v)} products: {', '.join(v)}",
                  "Give each battery variant its own code")
    return out


def parse_ticket_content(book, f, wbname, model_codes, model_names):
    s, rows = parse_simple(book, "Ticket Content")
    fields, values = [], []
    if not s:
        return fields, values
    hdr = rows[0][1]
    check_repeated_headers(f, wbname, s, rows[0][0], hdr)
    cols = defaultdict(list)
    for rn, cells in rows[1:]:
        for i, v in enumerate(cells):
            if i < len(hdr) and v != "":
                cols[i].append((rn, v))
    for i, h in enumerate(hdr):
        vals = cols.get(i, [])
        fields.append(dict(position=i + 1, field_name=norm(h), sample_or_values=" | ".join(norm(v) for _, v in vals)))
        for rn, v in vals:
            values.append(dict(field_name=norm(h), value=norm(v)))
            if v != v.strip():
                f.add("WARN", "conflict", wbname, s, rn, h, repr(v), "Trailing or leading space in dropdown value", "Trim")
    typos = {"out of warranry": "Out Of Warranty", "maintanance": "Maintenance"}
    for rn, cells in rows[1:]:
        for v in cells:
            for t, fix in typos.items():
                if t in v.lower():
                    f.add("WARN", "conflict", wbname, s, rn, "", v, f"Spelling: '{v.strip()}'", f"Use '{fix}'")
    codes = {m for m in model_codes}
    names = {m for m in model_names}
    for rn, cells in rows[1:]:
        for i, h in enumerate(hdr):
            hn = norm(h).lower()
            v = cells[i].strip() if i < len(cells) else ""
            if not v:
                continue
            if hn == "product category" and v not in codes:
                f.add("WARN", "conflict", wbname, s, rn, h, v, "Code not in Model Types (case or spelling differs)", "Use the Model Types code")
            if hn == "model type" and v not in names:
                f.add("WARN", "conflict", wbname, s, rn, h, v, "Name not in Model Types", "Use the Model Types name")
    if "uan no" in [norm(h).lower() for h in hdr]:
        f.add("INFO", "conflict", wbname, s, rows[0][0], "UAN No", "", "Ticket uses 'UAN No' while Model Details uses 'UIN'", "Use UIN everywhere")
    if "material code" in [norm(h).lower() for h in hdr]:
        f.add("INFO", "missing", wbname, s, rows[0][0], "Material Code/Name/Qty", "",
              "A ticket holds only one material line", "CRM stores parts as separate lines per crash")
    return fields, values


def parse_sp(book, f, wbname):
    s, rows = parse_simple(book, "SP Name")
    out = []
    if not s:
        return out
    check_repeated_headers(f, wbname, s, rows[0][0], rows[0][1])
    byname = defaultdict(list)
    for rn, cells in rows[1:]:
        c = [norm(x) for x in cells] + [""] * 2
        out.append(dict(sp_code=c[0], sp_name=c[1], source_row=rn))
        byname[key(c[1])].append(c[0])
        if c[1] != cells[1]:
            f.add("INFO", "conflict", wbname, s, rn, "SP Name", repr(cells[1]), "Extra spaces / possibly truncated name", "Use the full legal name")
    for k, codes in byname.items():
        if len(codes) > 1:
            f.add("INFO", "mapping", wbname, s, "", "SP Name", ", ".join(codes),
                  "Same service partner name has more than one SP code",
                  "Kept as one dealer with all codes; the code is picked on each invoice")
    return out


def parse_engineers(book, f, wbname):
    s, rows = parse_simple(book, "Engineer Master")
    out = []
    if not s:
        return out
    hdr = rows[0][1]
    check_repeated_headers(f, wbname, s, rows[0][0], hdr)
    for rn, cells in rows[1:]:
        c = [norm(x) for x in cells] + [""] * 11
        out.append(dict(engineer_name=c[0], engineer_code=c[1], engineer_type_options=c[2], sp_name=c[3],
                        engineer_type=c[4], pilot_licence_options=c[5], licence_category=c[6], rpc_no=c[7],
                        oem_training_options=c[8], oem_training_status=c[9], date_of_joining=c[10], source_row=rn))
        for i in (2, 5, 8):
            if "/" in c[i]:
                f.add("INFO", "conflict", wbname, s, rn, hdr[i], c[i], "Column holds the list of options, not a value", "Turn into a dropdown")
        if c[7].upper().startswith("XXX"):
            f.add("WARN", "missing", wbname, s, rn, "RPC No", c[7], "Remote pilot certificate number is a placeholder", "Fill the real RPC number")
    f.add("INFO", "missing", wbname, s, "", "Engineer Master", len(out), "Only sample engineer rows", "Supply the full engineer list")
    return out


def parse_staff(book, f, wbname):
    s, rows = parse_simple(book, "Sheet1")
    out = []
    if not s:
        return out
    hdr = [norm(h) for h in rows[0][1]]
    for rn, cells in rows[1:]:
        for i, v in enumerate(cells):
            if i < len(hdr) and v.strip():
                out.append(dict(department=hdr[i], person_name=norm(v)))
    return out


def parse_flows(book):
    out = []
    for s, rows in book.items():
        if "flow" not in s.lower():
            continue
        for rn, cells in rows:
            for ci, v in enumerate(cells):
                if v.strip():
                    out.append(dict(sheet=s, row=rn, column=ci + 1, step_text=norm(v)))
    return out


# --------------------------------------------------------------------------
# Cross-workbook checks
# --------------------------------------------------------------------------

def cross_checks(f, customers, sps, ticket_values, staff):
    sp_keys = {key(s["sp_name"]): s for s in sps}
    for c in customers.values():
        k = key(c["customer_name"])
        for sk, s in sp_keys.items():
            if k and sk and (k[:5] == sk[:5] or k.replace("tech", "") [:6] == sk[:6]):
                f.add("INFO", "mapping", "cross", "Model Details / SP Name", "", "Customer Name / SP Name",
                      f"{c['customer_name']} ~ {s['sp_name']} ({s['sp_code']})",
                      "Possibly the same company in two sheets", "Confirm and link to one dealer record")
    staff_names = {key(p["person_name"]) for p in staff}
    for v in ticket_values:
        if v["field_name"].lower() == "zsm name" and key(v["value"]) not in staff_names:
            f.add("INFO", "missing", "cross", "Ticket Content / Sheet1", "", "ZSM Name", v["value"],
                  "Zonal sales manager not in the staff list (Sheet1)", "Add to the user list")


# --------------------------------------------------------------------------
# Output
# --------------------------------------------------------------------------

def write_csv(path, rows, fields=None):
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if not rows:
        open(path, "w").close()
        return
    fields = fields or list(rows[0].keys())
    with open(path, "w", newline="", encoding="utf-8") as fh:
        w = csv.DictWriter(fh, fieldnames=fields, extrasaction="ignore")
        w.writeheader()
        w.writerows(rows)


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--customer-price", required=True)
    ap.add_argument("--crm-basic", required=True)
    ap.add_argument("--service-flow", required=True)
    ap.add_argument("--out", default="out")
    ap.add_argument("--as-of", default=dt.date.today().isoformat(), help="date used to compute warranty status")
    ap.add_argument("--margin-min", type=float, default=0.20)
    ap.add_argument("--margin-max", type=float, default=0.20)
    cfg = ap.parse_args(argv)
    cfg.as_of = dt.date.fromisoformat(cfg.as_of)
    try:
        price_book, pk = load_any(cfg.customer_price)
        basic_book, bk = load_any(cfg.crm_basic)
        flow_book, fk = load_any(cfg.service_flow)
    except Exception as e:  # noqa: BLE001
        print(f"Could not read input: {e}", file=sys.stderr)
        return 2
    f = Findings()
    for wb, kind in (("Customer_Price", pk), ("CRM_Basic_Details", bk), ("Service_Invoice_Work_Flow", fk)):
        if kind == "text":
            f.add("INFO", "source", wb, "", "", "", "", "Read from a text export: formulas, dropdown lists, hidden sheets and formatting are not visible",
                  "Run xlsx_inventory.py on the original .xlsx")

    comps, prices, activities = parse_price_list(price_book, f, cfg, "Customer_Price")
    kits = parse_child_parts(price_book, f, "Customer_Price")
    price_desc = {c["material_code"]: c["description"] for c in comps}
    drones, customers = parse_model_details(basic_book, f, cfg, "CRM_Basic_Details")
    bom = parse_bom(basic_book, f, "CRM_Basic_Details", set(price_desc), price_desc)
    bom_uom = {b["material_code"]: b["uom"] for b in bom}
    for c in comps:
        c["uom"] = {"NO": "EA", "M": "M"}.get(bom_uom.get(c["material_code"], ""), "")
    models = parse_model_types(basic_book, f, "CRM_Basic_Details")
    fields, tvals = parse_ticket_content(basic_book, f, "CRM_Basic_Details", {m["model_code"] for m in models}, {m["model_name"] for m in models})
    sps = parse_sp(basic_book, f, "CRM_Basic_Details")
    eng = parse_engineers(basic_book, f, "CRM_Basic_Details")
    staff = parse_staff(flow_book, f, "Service_Invoice_Work_Flow")
    flows = parse_flows(flow_book)
    cross_checks(f, customers, sps, tvals, staff)
    for wb in ("Service_Invoice_Work_Flow",):
        for what in ("invoice number format", "invoice line fields", "service/labour charge rates",
                     "travel, food and accommodation allowance rates or caps", "approval stages with owners and time limits",
                     "payment terms (15-day SLA start event)"):
            f.add("WARN", "missing", wb, "", "", what, "",
                  f"The workflow workbook describes the process as text boxes only; it has no {what}",
                  "Supply a sample service invoice and the finance rules")

    o = cfg.out
    write_csv(f"{o}/staging/components.csv", comps)
    write_csv(f"{o}/staging/component_prices.csv", prices)
    write_csv(f"{o}/staging/service_activities.csv", sorted(activities.values(), key=lambda a: a["activity_name"]))
    write_csv(f"{o}/staging/component_kits.csv", kits)
    write_csv(f"{o}/staging/drones.csv", drones)
    write_csv(f"{o}/staging/customers.csv", list(customers.values()))
    write_csv(f"{o}/staging/bom_lines.csv", bom)
    write_csv(f"{o}/staging/drone_models.csv", models)
    write_csv(f"{o}/staging/ticket_fields.csv", fields)
    write_csv(f"{o}/staging/ticket_dropdown_values.csv", tvals)
    write_csv(f"{o}/staging/service_partners.csv", sps)
    write_csv(f"{o}/staging/engineers.csv", eng)
    write_csv(f"{o}/staging/staff.csv", staff)
    write_csv(f"{o}/staging/workflow_steps.csv", flows)
    order = {"ERROR": 0, "WARN": 1, "INFO": 2}
    f.rows.sort(key=lambda r: (order[r["severity"]], r["workbook"], r["sheet"], str(r["row"]).zfill(6)))
    write_csv(f"{o}/reports/findings.csv", f.rows)
    with open(f"{o}/reports/summary.txt", "w", encoding="utf-8") as fh:
        fh.write(f"Dhaksha CRM import check, as of {cfg.as_of}\n")
        fh.write(f"components={len(comps)} prices={len(prices)} activities={len(activities)} kits_lines={len(kits)}\n")
        fh.write(f"drones={len(drones)} customers={len(customers)} bom_lines={len(bom)} models={len(models)}\n")
        fh.write(f"service_partners={len(sps)} engineers={len(eng)} staff={len(staff)}\n")
        fh.write(f"ERROR={f.count('ERROR')} WARN={f.count('WARN')} INFO={f.count('INFO')}\n")
    print(open(f"{o}/reports/summary.txt").read(), end="")
    return 1 if f.count("ERROR") else 0


if __name__ == "__main__":
    sys.exit(main())
