#!/usr/bin/env python3
"""List what a text export loses from an original .xlsx workbook.

For each sheet: dimensions, hidden state, merged ranges, data validations
(dropdown lists), formulas grouped by column with a sample, drawings/shapes
(flowchart boxes and arrows) and defined names. Writes a Markdown report.

Usage:  python3 -I xlsx_inventory.py Customer_Price.xlsx New_CRM_Basic_Details.xlsx \
            CRM_Service_Invoice_Work_Flow.xlsx --out xlsx_inventory.md
Needs openpyxl. Read-only: the workbooks are never modified.
"""
import argparse, re, sys, zipfile
from collections import defaultdict
from pathlib import Path

try:
    import openpyxl
except ImportError:
    sys.exit("openpyxl is required: python3 -m pip install openpyxl")


def shapes_in(path):
    """Count drawing shapes, connectors and their text per drawing part (flowcharts)."""
    out = {}
    with zipfile.ZipFile(path) as z:
        for name in z.namelist():
            if name.startswith("xl/drawings/drawing") and name.endswith(".xml"):
                xml = z.read(name).decode("utf8", "replace")
                texts = [t for t in re.findall(r"<a:t>([^<]*)</a:t>", xml) if t.strip()]
                out[name] = {"shapes": xml.count("<xdr:sp>") + xml.count("<xdr:sp "),
                             "connectors": xml.count("<xdr:cxnSp"),
                             "pictures": xml.count("<xdr:pic"),
                             "texts": texts}
    return out


def inventory(path):
    lines = [f"## {Path(path).name}", ""]
    wb = openpyxl.load_workbook(path, data_only=False)
    if wb.defined_names:
        lines.append("Defined names: " + ", ".join(
            f"`{n}` = {d.attr_text}" for n, d in wb.defined_names.items()))
        lines.append("")
    for ws in wb.worksheets:
        lines.append(f"### Sheet `{ws.title}`")
        lines.append(f"- State: {ws.sheet_state}; used range {ws.dimensions}; "
                     f"{ws.max_row} rows x {ws.max_column} columns")
        hidden_cols = [k for k, d in ws.column_dimensions.items() if d.hidden]
        hidden_rows = [k for k, d in ws.row_dimensions.items() if d.hidden]
        if hidden_cols: lines.append(f"- Hidden columns: {', '.join(hidden_cols)}")
        if hidden_rows: lines.append(f"- Hidden rows: {len(hidden_rows)} (first {hidden_rows[:10]})")
        if ws.merged_cells.ranges:
            lines.append(f"- Merged ranges ({len(ws.merged_cells.ranges)}): "
                         + ", ".join(str(r) for r in list(ws.merged_cells.ranges)[:20]))
        if ws.auto_filter and ws.auto_filter.ref:
            lines.append(f"- Auto filter: {ws.auto_filter.ref}")
        for dv in getattr(ws.data_validations, "dataValidation", []):
            lines.append(f"- Validation {dv.type} on {dv.sqref}: `{dv.formula1}`"
                         + (f" / `{dv.formula2}`" if dv.formula2 else ""))
        formulas = defaultdict(list)
        for row in ws.iter_rows():
            for c in row:
                if isinstance(c.value, str) and c.value.startswith("="):
                    formulas[c.column_letter].append((c.coordinate, c.value))
                elif type(c.value).__name__ == "ArrayFormula":
                    formulas[c.column_letter].append((c.coordinate, "{array} " + str(c.value.text)))
        if formulas:
            lines.append("- Formulas by column:")
            for col in sorted(formulas, key=lambda x: (len(x), x)):
                cells = formulas[col]
                header = ws[f"{col}1"].value
                pattern = defaultdict(int)
                for _, f in cells:
                    pattern[re.sub(r"(?<=[A-Z])\d+", "n", f)] += 1
                common = sorted(pattern.items(), key=lambda kv: -kv[1])
                lines.append(f"  - {col} ({header!r}): {len(cells)} cells; "
                             + "; ".join(f"`{p}` x{n}" for p, n in common[:3])
                             + (f"; {len(common) - 3} other patterns" if len(common) > 3 else ""))
        else:
            lines.append("- No formulas")
        lines.append("")
    shapes = shapes_in(path)
    if shapes:
        lines.append("### Drawings (flowchart shapes)")
        for part, s in shapes.items():
            lines.append(f"- {part}: {s['shapes']} shapes, {s['connectors']} connectors, "
                         f"{s['pictures']} pictures")
            for t in s["texts"][:60]:
                lines.append(f"  - {t}")
        lines.append("")
    return lines


def main():
    ap = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    ap.add_argument("workbooks", nargs="+")
    ap.add_argument("--out", default="xlsx_inventory.md")
    a = ap.parse_args()
    report = ["# Workbook structure inventory", ""]
    for p in a.workbooks:
        try:
            report += inventory(p)
        except Exception as e:  # keep going for the other files
            report += [f"## {Path(p).name}", f"Could not read: {e}", ""]
    Path(a.out).write_text("\n".join(report), encoding="utf8")
    print(f"wrote {a.out}")


if __name__ == "__main__":
    main()
