-- Load the staging CSVs written by scripts/dhaksha_import.py into the CRM schema.
-- Run only after the findings report has been reviewed and the ERROR rows fixed.
--   psql "$DATABASE_URL" -v ON_ERROR_STOP=1 -v staging=/path/to/out/staging \
--        -v price_list_name="Customer Price Jan'26" -v effective_from=2026-01-01 -f load_staging.sql
-- Masters are upserted; prices go into a NEW price list in DRAFT status (never overwrite an approved list).
\set ON_ERROR_STOP on
SET search_path = crm, public;
BEGIN;

CREATE TEMP TABLE s_components (material_code text, description text, hsn_code text, uom text, source text) ON COMMIT DROP;
CREATE TEMP TABLE s_prices (material_code text, gst_rate numeric, dealer_price numeric, dealer_margin_pct numeric,
  dealer_margin_amt numeric, customer_basic_price numeric, customer_price_incl_gst numeric, mrp_excl_gst numeric,
  procurement_cost numeric, activity_name text, std_hours numeric, storage_location text, source_row text) ON COMMIT DROP;
CREATE TEMP TABLE s_activities (activity_name text, std_hours numeric) ON COMMIT DROP;
CREATE TEMP TABLE s_models (segment text, model_code text, model_name text) ON COMMIT DROP;
CREATE TEMP TABLE s_customers (customer_code text, customer_type text, customer_name text, source_row text) ON COMMIT DROP;
CREATE TEMP TABLE s_drones (uin text, serial_no text, model_code text, customer_type text, customer_name text, invoice_date date,
  warranty_years numeric, warranty_expiry date, warranty_status_in_sheet text, source_row text) ON COMMIT DROP;
CREATE TEMP TABLE s_bom (model_code text, line_no int, level text, material_code text, description text, qty numeric, uom text) ON COMMIT DROP;
CREATE TEMP TABLE s_sp (sp_code text, sp_name text, source_row text) ON COMMIT DROP;

\set f :staging '/components.csv'
COPY s_components FROM :'f' WITH (FORMAT csv, HEADER true);
\set f :staging '/component_prices.csv'
COPY s_prices FROM :'f' WITH (FORMAT csv, HEADER true);
\set f :staging '/service_activities.csv'
COPY s_activities FROM :'f' WITH (FORMAT csv, HEADER true);
\set f :staging '/drone_models.csv'
COPY s_models FROM :'f' WITH (FORMAT csv, HEADER true);
\set f :staging '/customers.csv'
COPY s_customers FROM :'f' WITH (FORMAT csv, HEADER true);
\set f :staging '/drones.csv'
COPY s_drones FROM :'f' WITH (FORMAT csv, HEADER true);
\set f :staging '/bom_lines.csv'
COPY s_bom FROM :'f' WITH (FORMAT csv, HEADER true);
\set f :staging '/service_partners.csv'
COPY s_sp FROM :'f' WITH (FORMAT csv, HEADER true);

-- drone models (the battery rows share codes, so only drone segments are keyed by code)
INSERT INTO drone_models (model_code, model_name, segment)
SELECT DISTINCT ON (model_code) model_code, model_name, segment FROM s_models WHERE segment <> 'Battery'
ON CONFLICT (model_code) DO UPDATE SET model_name = EXCLUDED.model_name, segment = EXCLUDED.segment;
INSERT INTO drone_models (model_code, model_name, segment)
SELECT model_code || '-' || regexp_replace(model_name, '\D', '', 'g'), model_code || ' ' || model_name, segment
FROM s_models WHERE segment = 'Battery'
ON CONFLICT DO NOTHING;

INSERT INTO components (material_code, description, hsn_code, uom)
SELECT material_code, description, nullif(hsn_code, ''), coalesce(nullif(uom, ''), 'EA') FROM s_components
ON CONFLICT (material_code) DO UPDATE SET description = EXCLUDED.description, hsn_code = EXCLUDED.hsn_code;
-- BOM-only items (assembly codes, licence) become components without a price
INSERT INTO components (material_code, description, uom)
SELECT DISTINCT ON (material_code) material_code, description, CASE uom WHEN 'M' THEN 'M' ELSE 'EA' END FROM s_bom
ON CONFLICT (material_code) DO NOTHING;
INSERT INTO component_aliases (component_id, alias, source)
SELECT DISTINCT c.component_id, b.description, 'BOM ' || b.model_code
FROM s_bom b JOIN components c USING (material_code) WHERE lower(b.description) <> lower(c.description)
ON CONFLICT DO NOTHING;

INSERT INTO service_activities (name, std_hours) SELECT activity_name, std_hours FROM s_activities
ON CONFLICT (name) DO UPDATE SET std_hours = EXCLUDED.std_hours;

INSERT INTO price_lists (name, effective_from, status) VALUES (:'price_list_name', :'effective_from', 'DRAFT');
INSERT INTO component_prices (price_list_id, component_id, procurement_cost, dealer_price, gst_rate, dealer_margin_pct, mrp_excl_gst, activity_id)
SELECT currval(pg_get_serial_sequence('crm.price_lists', 'price_list_id')), c.component_id, p.procurement_cost,
       p.dealer_price, p.gst_rate, p.dealer_margin_pct, p.mrp_excl_gst, a.activity_id
FROM s_prices p JOIN components c USING (material_code)
LEFT JOIN service_activities a ON a.name = nullif(p.activity_name, '');

INSERT INTO bom_lines (model_code, line_no, level, component_id, qty, uom)
SELECT b.model_code, b.line_no, b.level, c.component_id, b.qty, b.uom FROM s_bom b JOIN components c USING (material_code)
ON CONFLICT DO NOTHING;
INSERT INTO component_models SELECT DISTINCT bl.component_id, bl.model_code FROM bom_lines bl ON CONFLICT DO NOTHING;

-- service partners become dealer records; all are authorised dealers (Maris, 18 Dec 2026).
-- One dealer per partner name; a partner with several SP codes (Tensilite) keeps all of them.
INSERT INTO dealers (dealer_code, legal_name, is_authorized)
SELECT 'DLR-' || min(sp_code), sp_name, true FROM s_sp GROUP BY sp_name
ON CONFLICT (dealer_code) DO NOTHING;
INSERT INTO dealer_sap_codes (dealer_id, sap_vendor_code)
SELECT d.dealer_id, s.sp_code FROM s_sp s JOIN dealers d ON d.legal_name = s.sp_name
ON CONFLICT (sap_vendor_code) DO NOTHING;

INSERT INTO customers (customer_code, customer_type, name)
SELECT customer_code,
       CASE customer_type WHEN 'IFFCO' THEN 'IFFCO' WHEN 'CIL' THEN 'CIL' WHEN 'CIL DIDI' THEN 'CIL_DIDI' WHEN 'RPTO' THEN 'RPTO'
                          WHEN 'Dealer' THEN 'DEALER_SALE' WHEN 'ITBP' THEN 'ITBP' ELSE 'OTHER' END::customer_type,
       customer_name
FROM s_customers ON CONFLICT (customer_code) DO NOTHING;
INSERT INTO legacy_id_map SELECT 'CRM_Basic_Details', 'Model Details', customer_name, 'customer', c.customer_id
FROM s_customers s JOIN customers c USING (customer_code) ON CONFLICT DO NOTHING;

INSERT INTO drones (uin, serial_no, model_code, customer_id, sale_invoice_date, warranty_years, warranty_expiry)
SELECT DISTINCT ON (serial_no) nullif(uin, serial_no), serial_no, model_code, c.customer_id, invoice_date, warranty_years, warranty_expiry
FROM s_drones d JOIN s_customers sc ON sc.customer_name = d.customer_name
JOIN customers c ON c.customer_code = sc.customer_code
ON CONFLICT (serial_no) DO NOTHING;

COMMIT;
SELECT (SELECT count(*) FROM components) AS components, (SELECT count(*) FROM component_prices) AS prices,
       (SELECT count(*) FROM drones) AS drones, (SELECT count(*) FROM customers) AS customers,
       (SELECT count(*) FROM dealers) AS dealers, (SELECT count(*) FROM dealer_sap_codes) AS sap_codes, (SELECT count(*) FROM bom_lines) AS bom_lines;
