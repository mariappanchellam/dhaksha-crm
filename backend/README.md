# Dhaksha CRM backend

The API server of the dealer CRM: the Qt 6 / C++ server from Dhaksha_Inventory (QtHttpServer),
extended for the CRM and moved from SQLite to PostgreSQL (QPSQL driver). It serves the schema
in `database/schema.sql` and follows the state diagrams in `docs/`.

| Path | What it holds |
|---|---|
| `openapi.yaml` | The API contract: 101 operations, each with the permission it needs |
| `server/` | `dhaksha_crm_server`: sign-in, users, masters, crash, inventory, invoice, payments, SLA job |
| `shared/`, `third_party/monocypher/` | Crypto copied unchanged from Dhaksha_Inventory, so existing accounts keep working |
| `tools/keytool.cpp` | `crm_keytool`: command-line stand-in for the client side of the login (tests, first admin) |
| `tests/e2e.py` | End-to-end test against a real PostgreSQL (452 checks) |

## What is built

- **Sign-in** as in Dhaksha_Inventory: Ed25519 key derived from user name and password, challenge
  and response, 12 hour session stored only as a hash. New accounts wait for approval against their
  key fingerprint. A forgotten password is a new key that an administrator approves; the old key
  and sessions then end.
- **Roles and permissions** from `database/seed_roles.sql`, checked on every operation. A dealer
  admin manages only its own dealer's users and can give dealer roles only.
- **Dealer isolation in the database.** Each request is one transaction that tells PostgreSQL who
  is asking (`app.party`, `app.dealer_id`, `app.customer_id`), so the row-level security policies of
  the schema apply. The server refuses to start with a database role that would bypass them.
- **Masters**: dealers with several SAP vendor codes, customers, drones (warranty status always
  computed), models, components, warehouses, engineers, price lists (draft, approve).
- **Price list from Excel**: `POST /api/price-lists/import` reads the price list workbook (.xlsx, or CSV), says what
  it would load, and with `load` creates the materials and a draft price list, which applies after approval.
- **Masters from Excel**: `POST /api/masters/import` reads the *CRM Basic Details* workbook (drone models, service
  partners with their SAP codes, drones with their customers, engineers), says what it would add, and with `load` adds it.
- **Pictures of materials**: `GET /api/components/{id}/image` gives the uploaded photo or a drawn illustration (no
  sign-in, so an image element can load it); upload and removal need `master.manage`.
  `--import-inventory-images <file>` copies the photos of a Dhaksha_Inventory database by material code.
- **First batch**: `--load-first-batch <dir>` loads `basic-details.xlsx` and `price-list.xlsx` without anybody signing in,
  each file once (checksum in the audit trail); the price list is approved at once. Used by the server package.
- **Prices by role**: customers get the customer price incl. GST only, technicians customer prices
  only, dealer price and margin need `price.view_dealer`, Dhaksha's cost is for Chennai only.
- **Crash flow**: report (customer, dealer or Chennai) with offline-safe `clientRef`, duplicate check,
  acknowledge, assign, field inspection, repair approval, repair progress, handover, QC, close.
  Every change is in the status history and the audit log.
- **Inventory**: balances per warehouse with dealer-owned and consignment stock kept apart, an
  append-only ledger, manual movements, parts requests, dispatch and receipt, reservation and
  consumption of parts on a crash. Stock cannot go negative or be reserved twice.
- **Invoices**: one parent invoice per crash, created with the first part; parts priced from the
  approved price list in force; service and allowance lines entered by the dealer; locked revisions
  (V1, V2, supplementary) that copy lines forward; technical verification, then financial approval
  line by line and per category; approved amounts stored as changes, never rewritten.
- **Parts invoices** (Maris, 24 Dec 2026): from a dealer's parts request the super admin raises Dhaksha's GST tax invoice
  for the parts the dealer bought (dealer-owned dispatches; consignment stock is not invoiced), at dealer price plus GST,
  CGST + SGST within the state and IGST across states by the two GSTINs. The invoice keeps seller, buyer, HSN and amounts
  as they were, is never edited (cancelled with a reason while nothing is paid), gets payments and reversals as entries, and
  prints as one page. Only the super admin raises, cancels and records payments; a dealer sees its own.
  This CRM is run without an inventory manager: the super admin also approves, rejects and dispatches parts requests and
  enters stock (the inventory manager role still exists and can do the same if it is ever given to someone).
- **Payments** per category with UTR, FARMS and PO references; part and full payments; reversals
  and adjustments instead of edits; the invoice is fully paid only when every category is settled.
- **15-day SLA**: the clock starts at first submission and never moves or pauses; bands and
  escalations are read from `sla_policies`; a job raises each escalation once and notifies the role
  named in the policy.
- **In-app notifications** for the main events, and an audit trail of every change.

Not built yet (later phases or parked): file attachments (S3), push / SMS / e-mail delivery,
per-device keys and signed approvals (Android phase), kits, pilots, editing the SLA policy through the API, AWS deployment.

## Build

Qt 6.8 or newer with the *Qt HTTP Server* module and the PostgreSQL driver, CMake, Ninja.

```bash
cmake -S backend -B build/backend -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=~/Qt/6.11.1/gcc_64
cmake --build build/backend
```

## Database

```bash
createdb crm
psql -d crm -v ON_ERROR_STOP=1 -f database/schema.sql
psql -d crm -v ON_ERROR_STOP=1 -f database/seed_roles.sql
psql -d crm -c "CREATE ROLE crm_api LOGIN"          # set its password outside the repository
psql -d crm -v ON_ERROR_STOP=1 -v api_role=crm_api -f database/api_role.sql
```

A database made by an earlier version is brought up to date with `database/updates.sql`, then `seed_roles.sql` and
`api_role.sql` again; all three can be loaded any number of times.

`api_role.sql` grants the API its rights. The API role must not own the tables: PostgreSQL skips
row-level security for a table's owner.

## Run

```bash
CRM_DB_PASSWORD=... build/backend/dhaksha_crm_server --port 8080 --db-host 127.0.0.1 --db-name crm --db-user crm_api
```

The database password comes from the environment (`CRM_DB_PASSWORD`) or a file
(`--db-password-file`), never from the command line or the repository. `--help` lists the options
(TLS certificate, CORS origin, `--db-sslmode require` for Amazon RDS, `--auth-rate-limit`).

**First super admin.** While no super admin exists the server prints a one-time setup code at
start-up (or takes it from `CRM_SETUP_CODE`). Register with it:

```bash
build/backend/crm_keytool register admin            # asks for the password, prints publicKey and proof
curl -X POST http://localhost:8080/api/register -H 'Content-Type: application/json' \
  -d '{"login":"admin","fullName":"...","publicKey":"...","proof":"...","setupCode":"..."}'
```

The code stops working as soon as a super admin exists. Everyone else registers and is approved.

**Accounts from Dhaksha_Inventory.**

```bash
build/backend/dhaksha_crm_server --db-name crm --db-user crm_api \
  --import-inventory-users dhaksha_inventory.db --user-map user_map.csv
```

`user_map.csv` has the lines `username,party,code,roles`, for example
`ravi,CHENNAI,,CHN_INVENTORY_MANAGER` or `kumar,DEALER,DLR-0003,DEALER_ADMIN;DEALER_ACCOUNTS`.
Each user keeps the same key, so the same user name and password sign in. Users not in the map
are listed and skipped.

## Test

```bash
python3 backend/tests/e2e.py --server build/backend/dhaksha_crm_server --keytool build/backend/crm_keytool \
  --pg-host 127.0.0.1 --pg-port 5432 --pg-admin postgres
```

It creates the database `crm_e2e` and the role `crm_e2e_api`, loads the schema, starts the server
and walks a crash from report to full payment, with made-up data only.

## Choices made where the design left room

These follow the Phase 1 design but were not spelled out in it. All were confirmed on 18 Dec 2026
("keep as built"). No account list was given, so no accounts are carried over from Dhaksha_Inventory
for now; the import command stays available.

Decided on 21 Dec 2026 (Maris): the super admin also has `price.view_dealer` and `price.manage`, so the first
administrator sees prices and loads and approves the price list. `database/seed_roles.sql` can be loaded again to bring
this into an existing database (the server package does it on update).

1. **Sessions** are stored in `refresh_tokens` (hash, 12 hours). Token rotation comes with the Android app.
2. **`database/api_role.sql`** is new; `schema.sql` is unchanged.
3. **Who reports a crash**: the customer, the Chennai CRM manager, and the dealer admin and dealer
   technician (decided 18 Dec 2026; not the dealer accounts role). A dealer's report is visible to that
   dealer at once; Chennai still acknowledges and assigns it.
4. **Duplicate check** looks 24 hours either side of the crash time on the same drone.
5. **Bill-to** is set at first submission: customer when the crash is out of warranty or the QC
   category is Pilot Error, otherwise Dhaksha. Customer-billed invoices go through the same
   verification, approval and payment steps.
6. **Submitting an invoice** needs the repair completed and every part marked as used.
7. **Approval order**: service manager verifies, then finance approves.
8. **Supplementary revision** is allowed from APPROVED only, as in the state diagram.
9. **Day-16 escalation** names the role `SENIOR_MANAGEMENT`, which is not in the role list: the breach
   is recorded but nobody is notified until that role exists.
10. **Crash closing** follows QC (`QC_PENDING` to `CLOSED`); it does not wait for the invoice to be paid.
