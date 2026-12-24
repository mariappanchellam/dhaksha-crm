-- Dhaksha CRM - recommended PostgreSQL schema (Phase 1 proposal, for approval)
-- Target: PostgreSQL 15+ (Amazon RDS). Money in INR as NUMERIC(14,2); unit prices NUMERIC(14,4).
-- Values marked "TBC" in comments depend on answers still open in the Phase 1 analysis.

BEGIN;
CREATE SCHEMA IF NOT EXISTS crm;
SET search_path = crm, public;
CREATE EXTENSION IF NOT EXISTS pgcrypto;      -- gen_random_uuid()

-- ---------------------------------------------------------------- enums
CREATE TYPE party_kind        AS ENUM ('CHENNAI','DEALER','CUSTOMER');
CREATE TYPE warehouse_owner   AS ENUM ('CHENNAI','DEALER');
CREATE TYPE stock_ownership   AS ENUM ('DEALER_OWNED','CONSIGNMENT');   -- Maris 18 Dec: dealers hold both kinds
CREATE TYPE customer_type     AS ENUM ('IFFCO','CIL','CIL_DIDI','RPTO','DEALER_SALE','ITBP','FARMER','OTHER'); -- from Model Details "Customer"
CREATE TYPE warranty_basis    AS ENUM ('IN_WARRANTY','OUT_OF_WARRANTY','AMC','INSURANCE');               -- Ticket "Warranty Status" + Repair Category
CREATE TYPE crash_source      AS ENUM ('CUSTOMER_APP','DEALER','CHENNAI','WHATSAPP_IMPORT');
CREATE TYPE crash_status      AS ENUM ('REPORTED','ACKNOWLEDGED','DEALER_ASSIGNED','FIELD_INSPECTION','ASSESSMENT_SUBMITTED',
                                       'REPAIR_APPROVED','PARTS_REQUESTED','PARTS_AVAILABLE','REPAIR_IN_PROGRESS',
                                       'REPAIR_COMPLETED','CUSTOMER_HANDOVER','QC_PENDING','CLOSED','REJECTED','BLOCKED','DUPLICATE');
CREATE TYPE invoice_status    AS ENUM ('DRAFT','SUBMITTED','VERIFICATION_PENDING','CLARIFICATION_REQUIRED','APPROVED',
                                       'PAYMENT_PROCESSING','PARTIALLY_PAID','FULLY_PAID','REJECTED','BLOCKED');
CREATE TYPE revision_kind     AS ENUM ('INITIAL','SUPPLEMENTARY','REVISED');
CREATE TYPE revision_status   AS ENUM ('DRAFT','SUBMITTED','CLARIFICATION_REQUIRED','APPROVED','REJECTED','SUPERSEDED');
CREATE TYPE ledger_category   AS ENUM ('COMPONENT','DEALER_MARGIN','SERVICE','TRAVEL','FOOD','ACCOMMODATION','OTHER_EXPENSE','TAX');
CREATE TYPE inv_txn_type      AS ENUM ('OPENING','INWARD','OUTWARD','ALLOCATION','RESERVE','UNRESERVE','TRANSFER_OUT','TRANSFER_IN',
                                       'CONSUME','RETURN','DAMAGE','ADJUSTMENT');
CREATE TYPE request_status    AS ENUM ('DRAFT','SUBMITTED','APPROVED','PARTIALLY_DISPATCHED','DISPATCHED','RECEIVED','CANCELLED','REJECTED');
CREATE TYPE sla_band          AS ENUM ('GREEN','GREEN_MONITOR','YELLOW','YELLOW_URGENT','RED');
CREATE TYPE notify_channel    AS ENUM ('PUSH','IN_APP','EMAIL','SMS','WHATSAPP');

-- ---------------------------------------------------------------- numbering (DHK-CR-2026-00001 etc.)
CREATE TABLE doc_sequences (
  prefix      text NOT NULL,           -- 'DHK-CR', 'DHK-INV', 'DHK-PR', 'DHK-ST', 'DHK-PAY'
  year        int  NOT NULL,
  next_value  int  NOT NULL DEFAULT 1,
  PRIMARY KEY (prefix, year)
);
CREATE FUNCTION next_doc_no(p_prefix text, p_year int) RETURNS text LANGUAGE plpgsql AS $$
DECLARE v int;
BEGIN
  INSERT INTO doc_sequences(prefix, year) VALUES (p_prefix, p_year) ON CONFLICT DO NOTHING;
  UPDATE doc_sequences SET next_value = next_value + 1
   WHERE prefix = p_prefix AND year = p_year RETURNING next_value - 1 INTO v;   -- row lock: gap-free per year
  RETURN format('%s-%s-%s', p_prefix, p_year, lpad(v::text, 5, '0'));
END $$;

-- ---------------------------------------------------------------- organisation, users, access
CREATE TABLE dealers (
  dealer_id          bigserial PRIMARY KEY,
  dealer_code        text NOT NULL UNIQUE,                 -- CRM id, e.g. DLR-0001
  legal_name         text NOT NULL,
  contact_person     text,
  mobile             text,
  email              text,
  gstin              text,
  address            text,
  latitude           numeric(9,6),
  longitude          numeric(9,6),
  initial_investment numeric(14,2),                        -- about 5,00,000 per dealer (spec)
  is_authorized      boolean NOT NULL DEFAULT true,           -- Maris 18 Dec: all 10 service partners are authorised
  status             text NOT NULL DEFAULT 'ACTIVE' CHECK (status IN ('ACTIVE','SUSPENDED','CLOSED')),
  created_at         timestamptz NOT NULL DEFAULT now(),
  updated_at         timestamptz NOT NULL DEFAULT now()
);

-- SAP service-partner codes. A dealer can have more than one; Tensilite has 54011807 and 54013328
-- (Maris 18 Dec: keep both, selectable under the dealer). The code is picked on each invoice.
CREATE TABLE dealer_sap_codes (
  dealer_id        bigint NOT NULL REFERENCES dealers ON DELETE CASCADE,
  sap_vendor_code  text NOT NULL UNIQUE,                   -- SP code from "SP Name" sheet, e.g. 54010937
  label            text,                                   -- optional, e.g. a branch name
  is_active        boolean NOT NULL DEFAULT true,
  created_at       timestamptz NOT NULL DEFAULT now(),
  PRIMARY KEY (dealer_id, sap_vendor_code)
);

CREATE TABLE roles (
  role_code   text PRIMARY KEY,   -- SUPER_ADMIN, CHN_CRM_MANAGER, CHN_INVENTORY_MANAGER, CHN_FINANCE_MANAGER, CHN_SERVICE_MANAGER,
                                  -- DEALER_ADMIN, DEALER_TECHNICIAN, DEALER_ACCOUNTS, CUSTOMER
  scope       party_kind NOT NULL,
  description text
);
CREATE TABLE permissions (
  permission_code text PRIMARY KEY,   -- e.g. invoice.approve, inventory.transfer, payment.record
  description     text
);
CREATE TABLE role_permissions (
  role_code       text REFERENCES roles,
  permission_code text REFERENCES permissions,
  PRIMARY KEY (role_code, permission_code)
);

CREATE TABLE customers (
  customer_id    bigserial PRIMARY KEY,
  customer_code  text NOT NULL UNIQUE,                 -- CUST-0001; legacy names kept in legacy_id_map
  customer_type  customer_type NOT NULL,
  name           text NOT NULL,
  parent_customer_id bigint REFERENCES customers,     -- e.g. a farmer group under CIL (TBC)
  gstin          text,
  contact_person text,
  mobile         text,
  email          text,
  address        text,
  district       text,
  state          text,
  postal_code    text,
  region         text CHECK (region IN ('North','South','East','West')),
  home_dealer_id bigint REFERENCES dealers,           -- dealer that normally serves this customer
  created_at     timestamptz NOT NULL DEFAULT now()
);

CREATE TABLE users (
  user_id        bigserial PRIMARY KEY,
  login          text NOT NULL UNIQUE,
  full_name      text NOT NULL,
  email          text,
  mobile         text,
  party          party_kind NOT NULL,
  dealer_id      bigint REFERENCES dealers,
  customer_id    bigint REFERENCES customers,
  department     text,                                   -- Service / Sales / Quality / Finance (Sheet1)
  password_hash  text,                                   -- Argon2id (server side), null for key-only legacy accounts
  status         text NOT NULL DEFAULT 'PENDING_APPROVAL' CHECK (status IN ('PENDING_APPROVAL','ACTIVE','BLOCKED')),
  created_at     timestamptz NOT NULL DEFAULT now(),
  CHECK ((party = 'DEALER')   = (dealer_id IS NOT NULL)),
  CHECK ((party = 'CUSTOMER') = (customer_id IS NOT NULL))
);
CREATE TABLE user_roles (
  user_id   bigint REFERENCES users ON DELETE CASCADE,
  role_code text REFERENCES roles,
  PRIMARY KEY (user_id, role_code)
);
-- Device keys: Ed25519 public keys, compatible with the existing Dhaksha_Inventory scheme
CREATE TABLE user_keys (
  key_id        bigserial PRIMARY KEY,
  user_id       bigint NOT NULL REFERENCES users ON DELETE CASCADE,
  algorithm     text NOT NULL DEFAULT 'Ed25519',
  public_key    bytea NOT NULL,
  fingerprint   text NOT NULL,
  key_origin    text NOT NULL CHECK (key_origin IN ('PASSWORD_DERIVED_LEGACY','DEVICE_KEYSTORE')),
  device_label  text,
  approved_by   bigint REFERENCES users,
  approved_at   timestamptz,
  revoked_at    timestamptz,
  created_at    timestamptz NOT NULL DEFAULT now(),
  UNIQUE (public_key)
);
CREATE TABLE refresh_tokens (
  token_hash    bytea PRIMARY KEY,
  user_id       bigint NOT NULL REFERENCES users ON DELETE CASCADE,
  key_id        bigint REFERENCES user_keys,
  family_id     uuid NOT NULL,                  -- rotation family; reuse of a spent token revokes the family
  issued_at     timestamptz NOT NULL DEFAULT now(),
  expires_at    timestamptz NOT NULL,
  replaced_by   bytea,
  revoked_at    timestamptz
);

CREATE TABLE engineers (
  engineer_id      bigserial PRIMARY KEY,
  engineer_code    text NOT NULL UNIQUE,         -- 5000156 (Dhaksha) / H10001 (partner)
  user_id          bigint UNIQUE REFERENCES users,
  name             text NOT NULL,
  dealer_id        bigint REFERENCES dealers,    -- null = Dhaksha service centre (DSC)
  engineer_type    text NOT NULL CHECK (engineer_type IN ('DSC','ASC')),
  licence_category text CHECK (licence_category IN ('Small','Medium')),
  rpc_no           text,                         -- remote pilot certificate
  oem_trained      boolean,
  date_of_joining  date
);

CREATE TABLE warehouses (
  warehouse_id    bigserial PRIMARY KEY,
  warehouse_code  text NOT NULL UNIQUE,
  owner           warehouse_owner NOT NULL,
  dealer_id       bigint REFERENCES dealers,
  name            text NOT NULL,
  sap_plant       text,                         -- e.g. DSVM; also the 'virtual plant' used today (TBC)
  sap_storage_loc text,                         -- e.g. DSRV
  contact_person  text, mobile text, email text, address text,
  latitude        numeric(9,6), longitude numeric(9,6),
  is_active       boolean NOT NULL DEFAULT true,
  CHECK ((owner = 'DEALER') = (dealer_id IS NOT NULL))
);

-- ---------------------------------------------------------------- products, drones, components
CREATE TABLE drone_models (
  model_code  text PRIMARY KEY,                 -- E10, E10P, E10Prime, E10ECO, E40, H1, DHQ4, MAL
  model_name  text NOT NULL UNIQUE,             -- DH-AGRIGATOR-E10 PLUS ...
  segment     text NOT NULL CHECK (segment IN ('Agri','Enterprise','Defence','Battery')),
  product_category text                         -- 'Drone' / 'Battery' / 'Charger' (TBC)
);

CREATE TABLE drones (
  drone_id          bigserial PRIMARY KEY,
  uin               text UNIQUE,                -- DGCA UIN, e.g. UA00CK4D0TC
  serial_no         text NOT NULL UNIQUE,       -- e.g. DHAGE10P230086
  model_code        text NOT NULL REFERENCES drone_models,
  customer_id       bigint REFERENCES customers,
  sold_via_dealer_id bigint REFERENCES dealers,
  sale_invoice_date date,
  warranty_years    numeric(3,1) NOT NULL DEFAULT 1,
  warranty_expiry   date,                       -- stored as given; status is computed, never stored
  amc_expiry        date,
  created_at        timestamptz NOT NULL DEFAULT now()
);
CREATE TABLE pilots (
  pilot_id     bigserial PRIMARY KEY,
  customer_id  bigint REFERENCES customers,
  user_id      bigint UNIQUE REFERENCES users,
  name         text NOT NULL,
  mobile       text,
  rpc_no       text
);

CREATE TABLE components (
  component_id   bigserial PRIMARY KEY,
  material_code  text NOT NULL UNIQUE,          -- SAP material, e.g. 17250
  description    text NOT NULL,
  hsn_code       text,
  uom            text NOT NULL DEFAULT 'EA',    -- BOM uses NO (each) and M (metre)
  is_serialised  boolean NOT NULL DEFAULT false,
  min_stock_qty  numeric(12,3) NOT NULL DEFAULT 0,
  reorder_level  numeric(12,3) NOT NULL DEFAULT 0,
  is_active      boolean NOT NULL DEFAULT true
);
CREATE TABLE component_images (                 -- one picture per material, shown in the materials list (as in Dhaksha_Inventory)
  component_id bigint PRIMARY KEY REFERENCES components ON DELETE CASCADE,
  image        bytea NOT NULL,
  mime         text NOT NULL CHECK (mime IN ('image/jpeg','image/png','image/webp')),
  updated_at   timestamptz NOT NULL DEFAULT now()
);
CREATE TABLE component_aliases (                -- other descriptions seen in BOM / tickets
  component_id bigint REFERENCES components ON DELETE CASCADE,
  alias        text NOT NULL,
  source       text,
  PRIMARY KEY (component_id, alias)
);
CREATE TABLE component_models (                 -- applicable drone models (from BOM; more BOMs to come)
  component_id bigint REFERENCES components,
  model_code   text REFERENCES drone_models,
  PRIMARY KEY (component_id, model_code)
);
CREATE TABLE bom_lines (
  model_code    text REFERENCES drone_models,
  line_no       int,
  level         text NOT NULL CHECK (level IN ('Packing-Assy','Field-Assy','Line-Assy','Sub-Assy')),
  component_id  bigint NOT NULL REFERENCES components,
  qty           numeric(12,3) NOT NULL CHECK (qty > 0),
  uom           text,
  PRIMARY KEY (model_code, line_no)
);
CREATE TABLE component_kits (                   -- "Child Parts": assembled sets built from children
  kit_component_id   bigint REFERENCES components,   -- null until a SAP code exists for the kit
  kit_name           text NOT NULL,
  child_component_id bigint NOT NULL REFERENCES components,
  qty                numeric(12,3) NOT NULL,
  cost_centre        text,
  plant              text,
  PRIMARY KEY (kit_name, child_component_id)
);
CREATE TABLE service_activities (
  activity_id    bigserial PRIMARY KEY,
  name           text NOT NULL UNIQUE,          -- 'Top plate replacement'
  std_hours      numeric(5,2) NOT NULL
);

-- price versions (one row per component per price list; never updated after approval)
CREATE TABLE price_lists (
  price_list_id   bigserial PRIMARY KEY,
  name            text NOT NULL,                -- "Customer Price Jan'26"
  effective_from  date NOT NULL,
  effective_to    date,
  status          text NOT NULL DEFAULT 'DRAFT' CHECK (status IN ('DRAFT','APPROVED','RETIRED')),
  import_batch_id bigint,
  approved_by     bigint REFERENCES users,
  approved_at     timestamptz
);
CREATE TABLE component_prices (
  price_list_id           bigint REFERENCES price_lists,
  component_id            bigint REFERENCES components,
  procurement_cost        numeric(14,4),        -- Dhaksha cost: NOT in workbook (TBC), Chennai finance only
  dealer_price            numeric(14,4) NOT NULL,   -- DP, excl. GST
  gst_rate                numeric(5,4)  NOT NULL,   -- 0.05 / 0.18
  dealer_margin_pct       numeric(6,4)  NOT NULL,   -- workbook: 0.20 (one item 0.10); spec says 0.10-0.15 (TBC)
  dealer_margin_amt       numeric(14,4) GENERATED ALWAYS AS (round(dealer_price * dealer_margin_pct, 4)) STORED,
  customer_basic_price    numeric(14,4) GENERATED ALWAYS AS (round(dealer_price * (1 + dealer_margin_pct), 4)) STORED,
  customer_price_incl_gst numeric(14,4) GENERATED ALWAYS AS (round(dealer_price * (1 + dealer_margin_pct) * (1 + gst_rate), 4)) STORED,
  mrp_excl_gst            numeric(14,4),        -- workbook: equals customer basic price
  activity_id             bigint REFERENCES service_activities,
  PRIMARY KEY (price_list_id, component_id)
);
CREATE TABLE service_rates (                     -- optional guide rates only: Maris 18 Dec, service charges vary per job, entered on the invoice and approved line by line
  rate_id        bigserial PRIMARY KEY,
  charge_type    text NOT NULL CHECK (charge_type IN ('INSPECTION','REPAIR','LABOUR_PER_HOUR','TECHNICIAN','OTHER')),
  amount         numeric(14,2) NOT NULL,
  gst_rate       numeric(5,4) NOT NULL,
  sac_code       text,
  effective_from date NOT NULL,
  effective_to   date
);
CREATE TABLE allowance_policies (                -- optional guide caps only: travel, food and stay vary per job
  policy_id      bigserial PRIMARY KEY,
  category       ledger_category NOT NULL CHECK (category IN ('TRAVEL','FOOD','ACCOMMODATION','OTHER_EXPENSE')),
  basis          text NOT NULL CHECK (basis IN ('PER_KM','PER_DAY','ACTUAL_WITH_CAP','FLAT')),
  rate           numeric(14,2),
  cap_amount     numeric(14,2),
  needs_receipt  boolean NOT NULL DEFAULT true,
  effective_from date NOT NULL,
  effective_to   date
);

-- ---------------------------------------------------------------- inventory
CREATE TABLE inventory_balances (
  warehouse_id  bigint REFERENCES warehouses,
  component_id  bigint REFERENCES components,
  ownership     stock_ownership NOT NULL DEFAULT 'DEALER_OWNED',  -- Chennai warehouses use CONSIGNMENT for Dhaksha-owned stock
  physical_qty  numeric(12,3) NOT NULL DEFAULT 0 CHECK (physical_qty  >= 0),
  reserved_qty  numeric(12,3) NOT NULL DEFAULT 0 CHECK (reserved_qty  >= 0),
  in_transit_qty numeric(12,3) NOT NULL DEFAULT 0 CHECK (in_transit_qty >= 0),
  damaged_qty   numeric(12,3) NOT NULL DEFAULT 0 CHECK (damaged_qty   >= 0),
  consumed_qty  numeric(12,3) NOT NULL DEFAULT 0 CHECK (consumed_qty  >= 0),  -- running total for dashboards
  available_qty numeric(12,3) GENERATED ALWAYS AS (physical_qty - reserved_qty) STORED,
  version       int NOT NULL DEFAULT 0,
  updated_at    timestamptz NOT NULL DEFAULT now(),
  PRIMARY KEY (warehouse_id, component_id, ownership),
  CHECK (reserved_qty <= physical_qty)          -- no double allocation, no negative available stock
);
CREATE TABLE inventory_transactions (            -- append-only ledger; balances are updated in the same DB transaction
  txn_id          bigserial PRIMARY KEY,
  txn_type        inv_txn_type NOT NULL,
  warehouse_id    bigint NOT NULL REFERENCES warehouses,
  component_id    bigint NOT NULL REFERENCES components,
  ownership       stock_ownership NOT NULL DEFAULT 'DEALER_OWNED',
  qty             numeric(12,3) NOT NULL CHECK (qty <> 0),   -- signed effect on the bucket named below
  bucket          text NOT NULL CHECK (bucket IN ('PHYSICAL','RESERVED','IN_TRANSIT','DAMAGED')),
  unit_value      numeric(14,4),                -- valuation at dealer price
  crash_id        bigint,
  invoice_id      bigint,
  parts_request_id bigint,
  transfer_id     bigint,
  reservation_id  bigint,
  remarks         text,
  created_by      bigint NOT NULL REFERENCES users,
  created_at      timestamptz NOT NULL DEFAULT now(),
  client_ref      uuid UNIQUE                   -- idempotency key from the Android app (offline sync)
);
CREATE TABLE stock_reservations (
  reservation_id  bigserial PRIMARY KEY,
  warehouse_id    bigint NOT NULL REFERENCES warehouses,
  component_id    bigint NOT NULL REFERENCES components,
  ownership       stock_ownership NOT NULL DEFAULT 'DEALER_OWNED',
  qty             numeric(12,3) NOT NULL CHECK (qty > 0),
  invoice_component_id bigint,
  status          text NOT NULL DEFAULT 'ACTIVE' CHECK (status IN ('ACTIVE','CONSUMED','RELEASED')),
  created_at      timestamptz NOT NULL DEFAULT now()
);
CREATE TABLE parts_requests (                    -- dealer asks Chennai for parts
  parts_request_id bigserial PRIMARY KEY,
  request_no       text NOT NULL UNIQUE,         -- DHK-PR-2026-00001
  dealer_id        bigint NOT NULL REFERENCES dealers,
  crash_id         bigint,
  invoice_id       bigint,
  status           request_status NOT NULL DEFAULT 'DRAFT',
  requested_by     bigint NOT NULL REFERENCES users,
  created_at       timestamptz NOT NULL DEFAULT now()
);
CREATE TABLE parts_request_lines (
  parts_request_id bigint REFERENCES parts_requests ON DELETE CASCADE,
  component_id     bigint REFERENCES components,
  qty_requested    numeric(12,3) NOT NULL CHECK (qty_requested > 0),
  qty_dispatched   numeric(12,3) NOT NULL DEFAULT 0,
  qty_received     numeric(12,3) NOT NULL DEFAULT 0,
  PRIMARY KEY (parts_request_id, component_id)
);
CREATE TABLE stock_transfers (
  transfer_id      bigserial PRIMARY KEY,
  transfer_no      text NOT NULL UNIQUE,         -- DHK-ST-2026-00001
  from_warehouse_id bigint NOT NULL REFERENCES warehouses,
  to_warehouse_id   bigint NOT NULL REFERENCES warehouses,
  parts_request_id bigint REFERENCES parts_requests,
  sap_document_no  text,                         -- spare part invoice in SAP when stock is billed to the dealer
  courier          text, tracking_no text,
  status           text NOT NULL DEFAULT 'CREATED' CHECK (status IN ('CREATED','DISPATCHED','RECEIVED','CANCELLED')),
  dispatched_at    timestamptz, received_at timestamptz,
  CHECK (from_warehouse_id <> to_warehouse_id)
);
CREATE TABLE stock_transfer_lines (
  transfer_id  bigint REFERENCES stock_transfers ON DELETE CASCADE,
  component_id bigint REFERENCES components,
  qty          numeric(12,3) NOT NULL CHECK (qty > 0),
  qty_received numeric(12,3),
  PRIMARY KEY (transfer_id, component_id)
);

-- ---------------------------------------------------------------- crash management
CREATE TABLE crash_reports (
  crash_id          bigserial PRIMARY KEY,
  crash_no          text NOT NULL UNIQUE,        -- DHK-CR-2026-00001
  legacy_ticket_no  text UNIQUE,                 -- existing CRM ticket (YYMMDDHHMM)
  drone_id          bigint NOT NULL REFERENCES drones,
  customer_id       bigint NOT NULL REFERENCES customers,
  pilot_id          bigint REFERENCES pilots,
  pilot_name        text, pilot_mobile text,
  crash_at          timestamptz NOT NULL,
  latitude          numeric(9,6), longitude numeric(9,6),
  address text, locality text, district text, state text, postal_code text,
  description       text,                        -- "Customer Statement"
  source            crash_source NOT NULL,
  reported_by       bigint NOT NULL REFERENCES users,
  ticket_type       text,                        -- Demo / Handholding / Service / Preventive Maintenance / Service On Wheels / Battery / Charger
  repair_category   text CHECK (repair_category IN ('L1','L2','L3','Insurance')),
  priority          text CHECK (priority IN ('High','Medium','Low')),
  warranty_basis    warranty_basis,              -- decided at assessment from drones.warranty_expiry + cause
  cause_category    text,                        -- Productive / Unproductive
  qc_category       text,                        -- Pilot Error / PM/HHT/DEMO / Not a Complaint / Component Failure / Electrical Component Failure
  qc_remarks        text,
  resolution        text,                        -- "Resolution"
  status            crash_status NOT NULL DEFAULT 'REPORTED',
  assigned_dealer_id bigint REFERENCES dealers,
  assigned_engineer_id bigint REFERENCES engineers,
  duplicate_of_crash_id bigint REFERENCES crash_reports,
  field_closed_at   timestamptz,                 -- "Field Closure Date"
  closed_at         timestamptz,                 -- "System Closure Date"
  client_ref        uuid UNIQUE,                 -- offline idempotency key
  created_at        timestamptz NOT NULL DEFAULT now(),
  updated_at        timestamptz NOT NULL DEFAULT now(),
  row_version       int NOT NULL DEFAULT 0       -- optimistic locking for two users editing one incident
);
CREATE INDEX ON crash_reports (assigned_dealer_id, status);
CREATE INDEX ON crash_reports (drone_id, crash_at);   -- duplicate detection: same drone within N hours
CREATE TABLE crash_status_history (
  id           bigserial PRIMARY KEY,
  crash_id     bigint NOT NULL REFERENCES crash_reports,
  from_status  crash_status,
  to_status    crash_status NOT NULL,
  changed_by   bigint NOT NULL REFERENCES users,
  changed_at   timestamptz NOT NULL DEFAULT now(),
  remarks      text,
  attachment_id bigint
);
CREATE TABLE dealer_assignments (
  assignment_id bigserial PRIMARY KEY,
  crash_id      bigint NOT NULL REFERENCES crash_reports,
  dealer_id     bigint NOT NULL REFERENCES dealers,
  engineer_id   bigint REFERENCES engineers,
  assigned_by   bigint NOT NULL REFERENCES users,
  assigned_at   timestamptz NOT NULL DEFAULT now(),
  appointment_at timestamptz,
  acknowledged_at timestamptz,
  released_at   timestamptz,
  reason        text
);
CREATE UNIQUE INDEX one_open_assignment ON dealer_assignments (crash_id) WHERE released_at IS NULL;
CREATE TABLE field_inspections (
  inspection_id bigserial PRIMARY KEY,
  crash_id      bigint NOT NULL REFERENCES crash_reports,
  engineer_id   bigint REFERENCES engineers,
  arrived_at    timestamptz,
  latitude      numeric(9,6), longitude numeric(9,6),
  drone_condition text,
  findings      text,                            -- "Service Engineer Findings"
  remarks       text,                            -- "Engineer Remarks"
  submitted_at  timestamptz,
  client_ref    uuid UNIQUE
);
CREATE TABLE inspection_findings (               -- damaged components found
  inspection_id bigint REFERENCES field_inspections ON DELETE CASCADE,
  component_id  bigint REFERENCES components,
  action        text NOT NULL CHECK (action IN ('REPLACE','REPAIR','NO_ACTION')),
  qty           numeric(12,3) NOT NULL CHECK (qty > 0),
  note          text,
  PRIMARY KEY (inspection_id, component_id, action)
);

-- ---------------------------------------------------------------- attachments (S3)
CREATE TABLE attachments (
  attachment_id bigserial PRIMARY KEY,
  s3_key        text NOT NULL UNIQUE,
  sha256        bytea NOT NULL,
  mime_type     text NOT NULL,
  bytes         bigint NOT NULL,
  kind          text NOT NULL CHECK (kind IN ('CRASH_PHOTO','CRASH_VIDEO','INSPECTION_PHOTO','JOB_SHEET','RECEIPT','INVOICE_PDF','OTHER')),
  crash_id      bigint REFERENCES crash_reports,
  invoice_id    bigint,
  captured_at   timestamptz, latitude numeric(9,6), longitude numeric(9,6),
  uploaded_by   bigint NOT NULL REFERENCES users,
  uploaded_at   timestamptz NOT NULL DEFAULT now()
);

-- ---------------------------------------------------------------- invoices
CREATE TABLE crash_invoices (
  invoice_id        bigserial PRIMARY KEY,
  invoice_no        text NOT NULL UNIQUE,        -- DHK-INV-2026-00001, kept through every revision
  crash_id          bigint NOT NULL UNIQUE REFERENCES crash_reports,  -- one primary invoice per crash
  dealer_id         bigint NOT NULL REFERENCES dealers,
  sap_vendor_code   text,                        -- which of the dealer's SAP codes this invoice is raised under
  bill_to           text NOT NULL DEFAULT 'DHAKSHA' CHECK (bill_to IN ('DHAKSHA','CUSTOMER')), -- Maris 18 Dec: Dhaksha pays in warranty, AMC and insurance; the customer pays out of warranty and for pilot error (qc_category 'Pilot Error')
  dealer_invoice_ref text,                       -- dealer's own GST invoice number
  status            invoice_status NOT NULL DEFAULT 'DRAFT',
  current_revision  int NOT NULL DEFAULT 1,
  first_submitted_at timestamptz,                -- SLA clock start = day the invoice is first raised (Maris 18 Dec); never reset by revisions
  verification_started_at timestamptz,
  approved_at       timestamptz,
  payment_initiated_at timestamptz,
  fully_paid_at     timestamptz,
  created_by        bigint NOT NULL REFERENCES users,
  created_at        timestamptz NOT NULL DEFAULT now(),
  row_version       int NOT NULL DEFAULT 0,
  FOREIGN KEY (dealer_id, sap_vendor_code) REFERENCES dealer_sap_codes (dealer_id, sap_vendor_code)
);
CREATE TABLE invoice_revisions (
  revision_id     bigserial PRIMARY KEY,
  invoice_id      bigint NOT NULL REFERENCES crash_invoices,
  revision_no     int NOT NULL,                  -- V1, V2, V3 ...
  kind            revision_kind NOT NULL,
  status          revision_status NOT NULL DEFAULT 'DRAFT',
  reason          text,
  submitted_at    timestamptz,
  decided_at      timestamptz,
  decided_by      bigint REFERENCES users,
  locked          boolean NOT NULL DEFAULT false, -- true once submitted; approved revisions never change
  UNIQUE (invoice_id, revision_no)
);
-- Each revision carries its full set of lines (copy-forward), so approved versions stay intact.
CREATE TABLE invoice_components (
  line_id          bigserial PRIMARY KEY,
  revision_id      bigint NOT NULL REFERENCES invoice_revisions,
  carried_from_line_id bigint REFERENCES invoice_components,
  component_id     bigint NOT NULL REFERENCES components,
  price_list_id    bigint NOT NULL REFERENCES price_lists,
  qty              numeric(12,3) NOT NULL CHECK (qty > 0),
  procurement_cost numeric(14,4),                -- snapshot, finance only
  dealer_price     numeric(14,4) NOT NULL,       -- snapshot; Dhaksha pays the dealer DP + margin (+GST) for parts (Maris 18 Dec)
  dealer_margin_pct numeric(6,4) NOT NULL CHECK (dealer_margin_pct BETWEEN 0 AND 0.5),
  dealer_margin_amt numeric(14,2) GENERATED ALWAYS AS (round(qty * dealer_price * dealer_margin_pct, 2)) STORED,
  component_amt    numeric(14,2) GENERATED ALWAYS AS (round(qty * dealer_price, 2)) STORED,
  gst_rate         numeric(5,4) NOT NULL,
  customer_price   numeric(14,4) NOT NULL,       -- snapshot of customer basic price
  source_warehouse_id bigint REFERENCES warehouses,
  reservation_id   bigint REFERENCES stock_reservations,
  stock_status     text NOT NULL DEFAULT 'PENDING' CHECK (stock_status IN ('PENDING','RESERVED','REQUESTED_FROM_CHENNAI','IN_TRANSIT','CONSUMED','RELEASED')),
  is_supplementary boolean NOT NULL DEFAULT false
);
CREATE TABLE invoice_service_charges (
  line_id      bigserial PRIMARY KEY,
  revision_id  bigint NOT NULL REFERENCES invoice_revisions,
  charge_type  text NOT NULL CHECK (charge_type IN ('INSPECTION','REPAIR','LABOUR','TECHNICIAN','OTHER')),
  activity_id  bigint REFERENCES service_activities,
  hours        numeric(6,2),
  amount       numeric(14,2) NOT NULL CHECK (amount >= 0),
  gst_rate     numeric(5,4) NOT NULL,
  note         text
);
CREATE TABLE invoice_allowances (
  line_id       bigserial PRIMARY KEY,
  revision_id   bigint NOT NULL REFERENCES invoice_revisions,
  category      ledger_category NOT NULL CHECK (category IN ('TRAVEL','FOOD','ACCOMMODATION','OTHER_EXPENSE')),
  amount        numeric(14,2) NOT NULL CHECK (amount >= 0),
  expense_date  date,
  km            numeric(8,1),
  attachment_id bigint REFERENCES attachments,  -- supporting receipt
  approval_status text NOT NULL DEFAULT 'PENDING' CHECK (approval_status IN ('PENDING','APPROVED','REJECTED')),
  note          text
);
-- Approved amount per ledger category, per invoice (written when a revision is approved; deltas for later revisions)
CREATE TABLE invoice_approved_amounts (
  invoice_id    bigint REFERENCES crash_invoices,
  revision_id   bigint REFERENCES invoice_revisions,
  category      ledger_category,
  amount        numeric(14,2) NOT NULL,
  approved_by   bigint NOT NULL REFERENCES users,
  approved_at   timestamptz NOT NULL DEFAULT now(),
  PRIMARY KEY (invoice_id, revision_id, category)
);
CREATE TABLE payment_transactions (              -- immutable; corrections are new rows of kind ADJUSTMENT/REVERSAL
  payment_id    bigserial PRIMARY KEY,
  payment_no    text NOT NULL UNIQUE,            -- DHK-PAY-2026-00001
  invoice_id    bigint NOT NULL REFERENCES crash_invoices,
  dealer_id     bigint NOT NULL REFERENCES dealers,
  category      ledger_category NOT NULL,
  kind          text NOT NULL DEFAULT 'PAYMENT' CHECK (kind IN ('PAYMENT','ADJUSTMENT','REVERSAL')),
  amount        numeric(14,2) NOT NULL CHECK (amount <> 0),
  paid_on       date NOT NULL,
  utr           text,
  bank_ref      text,
  farms_ref     text,                            -- FARMS approval reference (current finance system)
  po_no         text,                            -- PO raised by PO team
  remarks       text,
  recorded_by   bigint NOT NULL REFERENCES users,
  recorded_at   timestamptz NOT NULL DEFAULT now()
);
CREATE INDEX ON payment_transactions (invoice_id, category);

CREATE TABLE approval_records (
  approval_id   bigserial PRIMARY KEY,
  entity_type   text NOT NULL,                   -- INVOICE_REVISION, ALLOWANCE, PARTS_REQUEST, PRICE_LIST, IMPORT ...
  entity_id     bigint NOT NULL,
  action        text NOT NULL CHECK (action IN ('SUBMIT','APPROVE','REJECT','CLARIFY','RESUBMIT')),
  actor_id      bigint NOT NULL REFERENCES users,
  acted_at      timestamptz NOT NULL DEFAULT now(),
  remarks       text,
  signature     bytea,                           -- optional Ed25519 signature of the approved payload
  key_id        bigint REFERENCES user_keys
);

-- ---------------------------------------------------------------- SLA
CREATE TABLE sla_policies (
  policy_id     bigserial PRIMARY KEY,
  name          text NOT NULL,
  applies_to    text NOT NULL DEFAULT 'COMPONENT_AND_SERVICE',   -- allowances tracked on a separate clock (TBC)
  target_days   int NOT NULL DEFAULT 15,
  bands         jsonb NOT NULL DEFAULT '[{"to":5,"band":"GREEN"},{"to":10,"band":"GREEN_MONITOR"},{"to":12,"band":"YELLOW"},{"to":15,"band":"YELLOW_URGENT"},{"to":null,"band":"RED"}]',
  escalations   jsonb NOT NULL DEFAULT '[{"day":5,"to":"CHN_CRM_MANAGER","kind":"MONITOR"},{"day":10,"to":"CHN_FINANCE_MANAGER","kind":"REMINDER"},{"day":12,"to":"CHN_CRM_MANAGER","kind":"ESCALATE"},{"day":15,"to":"MANAGEMENT","kind":"URGENT"},{"day":16,"to":"SENIOR_MANAGEMENT","kind":"BREACH"}]',
  pause_on_clarification boolean NOT NULL DEFAULT false,         -- spec: do not silently reset; record waiting time
  effective_from date NOT NULL DEFAULT current_date,
  updated_by    bigint REFERENCES users
);
CREATE TABLE invoice_sla_events (
  id          bigserial PRIMARY KEY,
  invoice_id  bigint NOT NULL REFERENCES crash_invoices,
  event       text NOT NULL CHECK (event IN ('CLOCK_START','CLARIFICATION_OUT','CLARIFICATION_BACK','ESCALATION','BREACH','CLOCK_STOP')),
  at          timestamptz NOT NULL DEFAULT now(),
  detail      jsonb
);

-- ---------------------------------------------------------------- notifications, audit, imports
CREATE TABLE notifications (
  notification_id bigserial PRIMARY KEY,
  event_type    text NOT NULL,
  dedupe_key    text NOT NULL UNIQUE,            -- event + entity + recipient: no duplicate sends
  recipient_id  bigint NOT NULL REFERENCES users,
  dealer_id     bigint REFERENCES dealers,
  crash_id      bigint REFERENCES crash_reports,
  invoice_id    bigint REFERENCES crash_invoices,
  title         text NOT NULL,
  body          text NOT NULL,
  created_at    timestamptz NOT NULL DEFAULT now(),
  read_at       timestamptz,
  acknowledged_at timestamptz
);
CREATE TABLE notification_deliveries (
  notification_id bigint REFERENCES notifications ON DELETE CASCADE,
  channel       notify_channel,
  status        text NOT NULL DEFAULT 'QUEUED' CHECK (status IN ('QUEUED','SENT','DELIVERED','FAILED')),
  provider_ref  text,
  attempts      int NOT NULL DEFAULT 0,
  last_attempt_at timestamptz,
  PRIMARY KEY (notification_id, channel)
);
CREATE TABLE audit_logs (
  audit_id     bigserial PRIMARY KEY,
  at           timestamptz NOT NULL DEFAULT now(),
  actor_id     bigint REFERENCES users,
  action       text NOT NULL,
  entity_type  text NOT NULL,
  entity_id    text NOT NULL,
  crash_id     bigint, invoice_id bigint,
  old_value    jsonb, new_value jsonb,
  remarks      text,
  ip           inet,
  attachment_id bigint
);
CREATE TABLE import_batches (
  import_batch_id bigserial PRIMARY KEY,
  workbook     text NOT NULL,
  file_sha256  bytea NOT NULL,
  uploaded_by  bigint NOT NULL REFERENCES users,
  uploaded_at  timestamptz NOT NULL DEFAULT now(),
  status       text NOT NULL DEFAULT 'PREVIEW' CHECK (status IN ('PREVIEW','APPROVED','APPLIED','REJECTED')),
  findings     jsonb,                            -- output of dhaksha_import.py
  applied_at   timestamptz
);
CREATE TABLE legacy_id_map (                     -- old ids/names from the workbooks -> CRM records
  source_workbook text NOT NULL,
  source_sheet    text NOT NULL,
  legacy_value    text NOT NULL,
  entity_type     text NOT NULL,
  entity_id       bigint NOT NULL,
  PRIMARY KEY (source_workbook, source_sheet, legacy_value, entity_type)
);

-- ---------------------------------------------------------------- deferred foreign keys
ALTER TABLE inventory_transactions ADD FOREIGN KEY (crash_id) REFERENCES crash_reports,
  ADD FOREIGN KEY (invoice_id) REFERENCES crash_invoices, ADD FOREIGN KEY (parts_request_id) REFERENCES parts_requests,
  ADD FOREIGN KEY (transfer_id) REFERENCES stock_transfers, ADD FOREIGN KEY (reservation_id) REFERENCES stock_reservations;
ALTER TABLE parts_requests ADD FOREIGN KEY (crash_id) REFERENCES crash_reports, ADD FOREIGN KEY (invoice_id) REFERENCES crash_invoices;
ALTER TABLE attachments ADD FOREIGN KEY (invoice_id) REFERENCES crash_invoices;
ALTER TABLE crash_status_history ADD FOREIGN KEY (attachment_id) REFERENCES attachments;
ALTER TABLE stock_reservations ADD FOREIGN KEY (invoice_component_id) REFERENCES invoice_components;
ALTER TABLE price_lists ADD FOREIGN KEY (import_batch_id) REFERENCES import_batches;

-- ---------------------------------------------------------------- views
CREATE VIEW drone_warranty AS
SELECT d.drone_id, d.serial_no, d.uin, d.warranty_expiry,
       CASE WHEN d.amc_expiry >= current_date THEN 'AMC'
            WHEN d.warranty_expiry >= current_date THEN 'In Warranty'
            ELSE 'Out Of Warranty' END AS warranty_status
FROM drones d;

CREATE VIEW invoice_category_balances AS
SELECT i.invoice_id, i.invoice_no, i.dealer_id, c.category,
       coalesce((SELECT sum(a.amount) FROM invoice_approved_amounts a WHERE a.invoice_id = i.invoice_id AND a.category = c.category), 0) AS approved,
       coalesce((SELECT sum(p.amount) FROM payment_transactions p WHERE p.invoice_id = i.invoice_id AND p.category = c.category), 0) AS paid
FROM crash_invoices i CROSS JOIN unnest(enum_range(NULL::ledger_category)) AS c(category);

-- Fully paid only when every category with an approved amount is settled
CREATE VIEW invoice_settlement AS
SELECT invoice_id, sum(approved) AS approved, sum(paid) AS paid, sum(approved - paid) AS outstanding,
       bool_and(paid >= approved) AND sum(approved) > 0 AS fully_settled,
       sum(paid) > 0 AND NOT bool_and(paid >= approved) AS partially_settled
FROM invoice_category_balances GROUP BY invoice_id;

CREATE VIEW invoice_sla_age AS
SELECT i.invoice_id, i.invoice_no, i.dealer_id, i.first_submitted_at,
       (current_date - i.first_submitted_at::date) AS age_days,
       CASE WHEN s.fully_settled THEN 'GREEN'
            WHEN current_date - i.first_submitted_at::date <= 5  THEN 'GREEN'
            WHEN current_date - i.first_submitted_at::date <= 10 THEN 'GREEN_MONITOR'
            WHEN current_date - i.first_submitted_at::date <= 12 THEN 'YELLOW'
            WHEN current_date - i.first_submitted_at::date <= 15 THEN 'YELLOW_URGENT'
            ELSE 'RED' END::sla_band AS band    -- default thresholds; the service reads sla_policies.bands
FROM crash_invoices i LEFT JOIN invoice_settlement s USING (invoice_id)
WHERE i.first_submitted_at IS NOT NULL;

-- ---------------------------------------------------------------- integrity triggers
CREATE FUNCTION forbid_change() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN RAISE EXCEPTION '% is append-only', TG_TABLE_NAME; END $$;
CREATE TRIGGER payments_immutable  BEFORE UPDATE OR DELETE ON payment_transactions   FOR EACH ROW EXECUTE FUNCTION forbid_change();
CREATE TRIGGER inv_txn_immutable   BEFORE UPDATE OR DELETE ON inventory_transactions FOR EACH ROW EXECUTE FUNCTION forbid_change();
CREATE TRIGGER audit_immutable     BEFORE UPDATE OR DELETE ON audit_logs             FOR EACH ROW EXECUTE FUNCTION forbid_change();
CREATE TRIGGER approvals_immutable BEFORE UPDATE OR DELETE ON approval_records       FOR EACH ROW EXECUTE FUNCTION forbid_change();
CREATE TRIGGER approved_amt_immutable BEFORE UPDATE OR DELETE ON invoice_approved_amounts FOR EACH ROW EXECUTE FUNCTION forbid_change();

CREATE FUNCTION forbid_locked_line() RETURNS trigger LANGUAGE plpgsql AS $$
DECLARE rid bigint := coalesce(NEW.revision_id, OLD.revision_id);
BEGIN
  IF (SELECT locked FROM invoice_revisions WHERE revision_id = rid) THEN
    RAISE EXCEPTION 'revision % is locked; create a new revision instead', rid;
  END IF;
  RETURN coalesce(NEW, OLD);
END $$;
CREATE TRIGGER inv_comp_locked BEFORE INSERT OR UPDATE OR DELETE ON invoice_components      FOR EACH ROW EXECUTE FUNCTION forbid_locked_line();
CREATE TRIGGER inv_svc_locked  BEFORE INSERT OR UPDATE OR DELETE ON invoice_service_charges FOR EACH ROW EXECUTE FUNCTION forbid_locked_line();
CREATE TRIGGER inv_alw_locked  BEFORE INSERT OR UPDATE OR DELETE ON invoice_allowances      FOR EACH ROW EXECUTE FUNCTION forbid_locked_line();

CREATE FUNCTION forbid_approved_revision_change() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  IF OLD.status = 'APPROVED' AND NEW.status NOT IN ('APPROVED','SUPERSEDED') THEN
    RAISE EXCEPTION 'approved revision % cannot change status to %', OLD.revision_id, NEW.status;
  END IF;
  IF OLD.locked AND NOT NEW.locked THEN RAISE EXCEPTION 'revision % cannot be unlocked', OLD.revision_id; END IF;
  RETURN NEW;
END $$;
CREATE TRIGGER revision_guard BEFORE UPDATE ON invoice_revisions FOR EACH ROW EXECUTE FUNCTION forbid_approved_revision_change();

CREATE FUNCTION keep_first_submission() RETURNS trigger LANGUAGE plpgsql AS $$
BEGIN
  IF OLD.first_submitted_at IS NOT NULL AND NEW.first_submitted_at IS DISTINCT FROM OLD.first_submitted_at THEN
    RAISE EXCEPTION 'SLA start date of invoice % cannot be changed', OLD.invoice_no;
  END IF;
  RETURN NEW;
END $$;
CREATE TRIGGER sla_start_guard BEFORE UPDATE ON crash_invoices FOR EACH ROW EXECUTE FUNCTION keep_first_submission();

-- ---------------------------------------------------------------- dealer data isolation (row level security)
-- The API sets: SET LOCAL app.party = 'DEALER'; SET LOCAL app.dealer_id = '<id>'; (or 'CHENNAI' / 'CUSTOMER' + app.customer_id)
CREATE FUNCTION app_party() RETURNS text LANGUAGE sql STABLE AS $$ SELECT current_setting('app.party', true) $$;
CREATE FUNCTION app_dealer() RETURNS bigint LANGUAGE sql STABLE AS $$ SELECT nullif(current_setting('app.dealer_id', true), '')::bigint $$;
CREATE FUNCTION app_customer() RETURNS bigint LANGUAGE sql STABLE AS $$ SELECT nullif(current_setting('app.customer_id', true), '')::bigint $$;

ALTER TABLE crash_reports ENABLE ROW LEVEL SECURITY;
CREATE POLICY crash_scope ON crash_reports USING (
  app_party() = 'CHENNAI'
  OR (app_party() = 'DEALER'   AND assigned_dealer_id = app_dealer())
  OR (app_party() = 'CUSTOMER' AND customer_id = app_customer()));
ALTER TABLE crash_invoices ENABLE ROW LEVEL SECURITY;
CREATE POLICY invoice_scope ON crash_invoices USING (
  app_party() = 'CHENNAI' OR (app_party() = 'DEALER' AND dealer_id = app_dealer()));
ALTER TABLE payment_transactions ENABLE ROW LEVEL SECURITY;
CREATE POLICY payment_scope ON payment_transactions USING (
  app_party() = 'CHENNAI' OR (app_party() = 'DEALER' AND dealer_id = app_dealer()));
ALTER TABLE warehouses ENABLE ROW LEVEL SECURITY;
CREATE POLICY warehouse_scope ON warehouses USING (
  app_party() = 'CHENNAI' OR owner = 'CHENNAI' OR (app_party() = 'DEALER' AND dealer_id = app_dealer()));
ALTER TABLE inventory_balances ENABLE ROW LEVEL SECURITY;
CREATE POLICY balance_scope ON inventory_balances USING (
  app_party() = 'CHENNAI'
  OR EXISTS (SELECT 1 FROM warehouses w WHERE w.warehouse_id = inventory_balances.warehouse_id
             AND (w.owner = 'CHENNAI' OR (app_party() = 'DEALER' AND w.dealer_id = app_dealer()))));
-- Customers never read component_prices (procurement cost, dealer price, margin): enforced by API role + column grants.

-- ---------------------------------------------------------------- parts invoices (Dhaksha bills a dealer for parts it bought)
-- Maris, 24 Dec 2026: raised by the super admin from a dealer's parts request, at dealer price plus GST, for
-- bought (dealer-owned) parts only, as the real GST tax invoice. An issued invoice is never edited: it is
-- cancelled with a reason, and payments are entries that are never changed.
CREATE TABLE IF NOT EXISTS company_profile (      -- the seller printed on the tax invoice (one row)
  id            int PRIMARY KEY DEFAULT 1 CHECK (id = 1),
  legal_name    text, gstin text, pan text, address text, phone text, email text,
  bank_name     text, bank_account text, bank_ifsc text,
  invoice_note  text,                               -- terms printed under the invoice
  updated_at    timestamptz NOT NULL DEFAULT now()
);
CREATE TABLE IF NOT EXISTS parts_invoices (
  parts_invoice_id bigserial PRIMARY KEY,
  invoice_no       text NOT NULL UNIQUE,            -- DPI-2026-00001 (GST: at most 16 characters, consecutive)
  parts_request_id bigint NOT NULL REFERENCES parts_requests,
  dealer_id        bigint NOT NULL REFERENCES dealers,
  invoice_date     date NOT NULL DEFAULT ((now() AT TIME ZONE 'Asia/Kolkata')::date),
  status           text NOT NULL DEFAULT 'ISSUED' CHECK (status IN ('ISSUED','CANCELLED')),
  seller           jsonb NOT NULL,                  -- company_profile as it was on the day
  buyer            jsonb NOT NULL,                  -- dealer name, GSTIN, address as they were on the day
  place_of_supply  text NOT NULL,                   -- GST state code of the dealer, e.g. 33
  inter_state      boolean NOT NULL,                -- true: IGST; false: CGST + SGST
  taxable_total    numeric(14,2) NOT NULL,
  cgst             numeric(14,2) NOT NULL DEFAULT 0,
  sgst             numeric(14,2) NOT NULL DEFAULT 0,
  igst             numeric(14,2) NOT NULL DEFAULT 0,
  total            numeric(14,2) NOT NULL,
  created_by       bigint REFERENCES users,
  created_at       timestamptz NOT NULL DEFAULT now(),
  cancelled_at     timestamptz, cancelled_by bigint REFERENCES users, cancel_reason text
);
CREATE TABLE IF NOT EXISTS parts_invoice_lines (
  parts_invoice_id bigint REFERENCES parts_invoices ON DELETE CASCADE,
  line_no          int NOT NULL,
  component_id     bigint NOT NULL REFERENCES components,
  material_code    text NOT NULL, description text NOT NULL, hsn_code text NOT NULL, uom text NOT NULL,
  qty              numeric(12,3) NOT NULL CHECK (qty > 0),
  unit_price       numeric(14,2) NOT NULL,          -- dealer price, before GST
  gst_rate         numeric(5,4) NOT NULL,
  taxable          numeric(14,2) NOT NULL,
  tax              numeric(14,2) NOT NULL,
  line_total       numeric(14,2) NOT NULL,
  PRIMARY KEY (parts_invoice_id, line_no)
);
CREATE TABLE IF NOT EXISTS parts_invoice_payments (
  payment_id       bigserial PRIMARY KEY,
  parts_invoice_id bigint NOT NULL REFERENCES parts_invoices,
  dealer_id        bigint NOT NULL REFERENCES dealers,
  kind             text NOT NULL CHECK (kind IN ('PAYMENT','REVERSAL')),
  amount           numeric(14,2) NOT NULL CHECK (amount > 0),
  paid_on          date NOT NULL,
  reference        text,                             -- UTR / cheque number
  mode             text,
  remarks          text,
  created_by       bigint REFERENCES users,
  created_at       timestamptz NOT NULL DEFAULT now()
);
DROP TRIGGER IF EXISTS parts_payments_immutable ON parts_invoice_payments;
CREATE TRIGGER parts_payments_immutable BEFORE UPDATE OR DELETE ON parts_invoice_payments FOR EACH ROW EXECUTE FUNCTION forbid_change();
DROP TRIGGER IF EXISTS parts_invoice_lines_immutable ON parts_invoice_lines;
CREATE TRIGGER parts_invoice_lines_immutable BEFORE UPDATE OR DELETE ON parts_invoice_lines FOR EACH ROW EXECUTE FUNCTION forbid_change();
-- a dealer sees its own parts invoices only
ALTER TABLE parts_invoices ENABLE ROW LEVEL SECURITY;
DROP POLICY IF EXISTS parts_invoice_scope ON parts_invoices;
CREATE POLICY parts_invoice_scope ON parts_invoices USING (
  app_party() = 'CHENNAI' OR (app_party() = 'DEALER' AND dealer_id = app_dealer()));
ALTER TABLE parts_invoice_payments ENABLE ROW LEVEL SECURITY;
DROP POLICY IF EXISTS parts_invoice_payment_scope ON parts_invoice_payments;
CREATE POLICY parts_invoice_payment_scope ON parts_invoice_payments USING (
  app_party() = 'CHENNAI' OR (app_party() = 'DEALER' AND dealer_id = app_dealer()));
ALTER TABLE parts_invoice_lines ENABLE ROW LEVEL SECURITY;
DROP POLICY IF EXISTS parts_invoice_line_scope ON parts_invoice_lines;
CREATE POLICY parts_invoice_line_scope ON parts_invoice_lines USING (
  EXISTS (SELECT 1 FROM parts_invoices p WHERE p.parts_invoice_id = parts_invoice_lines.parts_invoice_id));

COMMIT;
