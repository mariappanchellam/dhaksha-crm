-- Brings a database made by an earlier version up to this version. It can be loaded any number of
-- times: every statement only adds what is missing. Load after it: seed_roles.sql and api_role.sql.
-- (A new database made from schema.sql already has all of this.)
SET search_path = crm, public;
SET client_min_messages = warning;   -- no notice for what is already there
BEGIN;
-- 1.5.0: one picture per material
CREATE TABLE IF NOT EXISTS component_images (
  component_id bigint PRIMARY KEY REFERENCES components ON DELETE CASCADE,
  image        bytea NOT NULL,
  mime         text NOT NULL CHECK (mime IN ('image/jpeg','image/png','image/webp')),
  updated_at   timestamptz NOT NULL DEFAULT now()
);
-- 1.7.0: parts invoices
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
-- 1.8.0: the inventory manager role is removed (Maris, 24 Dec 2026: this CRM has no inventory manager;
-- the super admin does that work). Accounts that held it keep their other roles.
DELETE FROM user_roles WHERE role_code = 'CHN_INVENTORY_MANAGER';
DELETE FROM role_permissions WHERE role_code = 'CHN_INVENTORY_MANAGER';
DELETE FROM roles WHERE role_code = 'CHN_INVENTORY_MANAGER';
COMMIT;
