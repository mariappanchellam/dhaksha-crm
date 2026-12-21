# Dhaksha dealer CRM

Dealer management, drone crash management, inventory, service invoicing and payment
tracking (15-day SLA) for Dhaksha Unmanned Systems.

**Aim (stated by the owner, 19 Dec 2026):** avoid confusion and keep everything simple. This portal is meant
to replace complex tools such as Zoho, so every screen and step should be the plainest one that does the job.

**Status: Phase 1 (analysis and design) approved on 18 Dec 2026. Phase 2 (backend and
database) is in progress:** the API server is in `backend/`, and the application for Android,
Windows and Linux is in `app/` (first version). The server installs as a Linux service (`infra/README.md`). The browser version is the same application, published by the server. Parked: the meaning of "CIL DIDI".

Private repository: contains internal business design. Do not make it public.
Raw workbooks, text exports, staging CSVs and reports are kept out of git (see `.gitignore`).

## Layout

| Folder | What it holds | Phase |
|---|---|---|
| `docs/` | ER diagram, current and proposed workflows, crash and invoice state machines (Mermaid); `docs/how-to-invoice-and-follow-up.md`: who does what from a crash to a paid invoice | 1 |
| `database/schema.sql` | Proposed PostgreSQL 16 schema (schema `crm`), with row-level security, append-only ledgers and invoice revisions | 1 |
| `database/seed_roles.sql` | Proposed roles and permissions | 1 |
| `database/load_staging.sql` | Loads the import script's staging CSVs into the schema | 1 |
| `database/updates.sql` | Brings a database made by an earlier version up to the current one (can be loaded any number of times) | 2 |
| `database/api_role.sql` | Rights of the database role the API connects as (needed for row-level security) | 2 |
| `scripts/dhaksha_import.py` | Reads the three workbooks (.xlsx or text export), validates, writes staging CSVs and a findings report | 1 |
| `scripts/xlsx_inventory.py` | Lists formulas, dropdowns, hidden sheets, merged cells and flowchart shapes in the original .xlsx files | 1 |
| `backend/` | API server: Qt 6 / C++ (reused from Dhaksha_Inventory) on PostgreSQL, with an OpenAPI contract. See `backend/README.md` | 2 |
| `app/web/`, `scripts/build_web.sh` | Browser version: the same application built for WebAssembly, published by the server at its own address | 3 |
| `app/` | The application for Android phones, Windows and Linux: one Qt Quick program for all roles, with offline use for crash reports and inspections. See `app/README.md` | 4 |
| `scripts/build_android.sh`, `scripts/build_windows.sh`, `scripts/build_linux.sh` and helpers | Build the APK, the Windows installer and the Linux packages | 4 |
| `infra/` | Hosting: installer of the server as a Linux service (`scripts/package_server.sh`) and the install steps in `infra/README.md`. Runs beside Dhaksha Live and Dhaksha Inventory on the AWS machine | 7 |

The design document with the analysis, open questions, roles and screen specs is kept
in the project's Claude Doc "Dhaksha CRM – Excel analysis and system design (stage 1)".

## Running the Phase 1 tools

```bash
python3 -m pip install openpyxl
python3 -I scripts/dhaksha_import.py \
  --customer-price Customer_Price.xlsx \
  --crm-basic New_CRM_Basic_Details.xlsx \
  --service-flow CRM_Service_Invoice_Work_Flow.xlsx \
  --out out --as-of 2026-12-18
# exit code 0 = clean, 1 = errors to fix in the workbooks, 2 = unreadable input
python3 -I scripts/xlsx_inventory.py *.xlsx --out out/xlsx_inventory.md

createdb crm
psql -d crm -v ON_ERROR_STOP=1 -f database/schema.sql
psql -d crm -v ON_ERROR_STOP=1 -f database/seed_roles.sql
psql -d crm -v ON_ERROR_STOP=1 -v staging="$PWD/out/staging" \
  -v price_list_name="Customer Price Jan'26" -v effective_from=2026-01-01 \
  -f database/load_staging.sql
```

## Security rules carried into every phase

- No AWS keys, database passwords or private keys in code, config files or the Android app.
  Secrets come from AWS Secrets Manager and KMS at run time.
- Keys and signatures add to user login and server-side authorisation; they never replace them.
- Payments, approvals, inventory movements and audit logs are append-only.
- Customers never see dealer prices, margins or procurement costs.
