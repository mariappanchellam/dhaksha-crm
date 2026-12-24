-- Roles and permissions. Load after schema.sql. The file can be loaded again at any time:
-- it adds what is missing and never takes a permission away.
SET search_path = crm, public;
BEGIN;
INSERT INTO roles (role_code, scope, description) VALUES
 ('SUPER_ADMIN',           'CHENNAI',  'Users, roles, masters, price lists, settings; no financial approval by default'),
 ('CHN_CRM_MANAGER',       'CHENNAI',  'Crash intake, dealer assignment, repair approval, SLA follow-up'),
 ('CHN_SERVICE_MANAGER',   'CHENNAI',  'Technical review of assessments, QC, invoice technical verification'),
 ('CHN_INVENTORY_MANAGER', 'CHENNAI',  'Stock, parts requests, transfers, price lists (draft)'),
 ('CHN_FINANCE_MANAGER',   'CHENNAI',  'Invoice financial approval, payments, FARMS and PO references'),
 ('MANAGEMENT',            'CHENNAI',  'Read-only dashboards and SLA escalations'),
 ('DEALER_ADMIN',          'DEALER',   'Dealer owner: own users, stock, invoices, payments view'),
 ('DEALER_TECHNICIAN',     'DEALER',   'Field inspection, repair, parts consumption, photos'),
 ('DEALER_ACCOUNTS',       'DEALER',   'Prepare and submit invoices, answer clarifications'),
 ('CUSTOMER',              'CUSTOMER', 'Own drones, crash reporting, repair status')
ON CONFLICT (role_code) DO UPDATE SET description = EXCLUDED.description;
INSERT INTO permissions (permission_code, description) VALUES
 ('crash.report','Report a crash'), ('crash.view_own','See own crashes'), ('crash.view_all','See all crashes'),
 ('crash.assign','Assign a dealer'), ('crash.inspect','Record field inspection'), ('crash.approve_repair','Approve or reject repair'),
 ('crash.update_repair','Update repair progress'), ('crash.qc','QC and close'),
 ('inventory.view_own','See own stock'), ('inventory.view_all','See all stock'), ('inventory.consume','Consume parts on a crash'),
 ('inventory.request','Request parts from Chennai'), ('inventory.dispatch','Approve and dispatch parts'), ('inventory.adjust','Stock adjustment'),
 ('price.view_dealer','See dealer price and margin'), ('price.view_customer','See customer price only'), ('price.manage','Draft and publish price lists'),
 ('invoice.prepare','Prepare and submit invoice revisions'), ('invoice.verify','Technical verification'), ('invoice.approve','Financial approval'),
 ('payment.record','Record payments'), ('payment.view_own','See own payments'),
 ('report.view','Dashboards and reports'), ('user.manage_own','Manage own dealer users'), ('user.manage_all','Manage all users and roles'),
 ('master.manage','Edit masters (models, components, dealers, customers)'),
 ('parts_invoice.raise','Raise, cancel and record payment of parts invoices to dealers; company details'),
 ('parts_invoice.view_all','See all parts invoices'), ('parts_invoice.view_own','See own dealer''s parts invoices')
ON CONFLICT (permission_code) DO NOTHING;
INSERT INTO role_permissions (role_code, permission_code)
SELECT r, p FROM (VALUES
 -- 21 Dec 2026 (Maris): the administrator also sees prices and loads and approves the price list
 -- 24 Dec 2026 (Maris): only the super admin raises parts invoices to dealers; this CRM is run without an inventory
 -- manager, so the super admin also approves, rejects and dispatches parts requests and enters stock
 ('SUPER_ADMIN', ARRAY['crash.view_all','inventory.view_all','report.view','user.manage_all','master.manage','price.view_dealer','price.manage','parts_invoice.raise','parts_invoice.view_all','inventory.dispatch','inventory.adjust']),
 ('CHN_CRM_MANAGER', ARRAY['crash.report','crash.view_all','crash.assign','crash.approve_repair','crash.qc','inventory.view_all','price.view_dealer','report.view']),
 ('CHN_SERVICE_MANAGER', ARRAY['crash.view_all','crash.approve_repair','crash.qc','invoice.verify','inventory.view_all','price.view_dealer','report.view']),
 ('CHN_INVENTORY_MANAGER', ARRAY['crash.view_all','inventory.view_all','inventory.dispatch','inventory.adjust','price.view_dealer','price.manage','report.view','parts_invoice.view_all']),
 ('CHN_FINANCE_MANAGER', ARRAY['crash.view_all','price.view_dealer','invoice.approve','payment.record','report.view','parts_invoice.view_all']),
 ('MANAGEMENT', ARRAY['crash.view_all','inventory.view_all','price.view_dealer','report.view','parts_invoice.view_all']),
 ('DEALER_ADMIN', ARRAY['crash.report','crash.view_own','crash.inspect','crash.update_repair','inventory.view_own','inventory.consume','inventory.request','price.view_dealer','invoice.prepare','payment.view_own','user.manage_own','report.view','parts_invoice.view_own']),
 ('DEALER_TECHNICIAN', ARRAY['crash.report','crash.view_own','crash.inspect','crash.update_repair','inventory.view_own','inventory.consume','inventory.request','price.view_customer']),
 ('DEALER_ACCOUNTS', ARRAY['crash.view_own','inventory.view_own','price.view_dealer','invoice.prepare','payment.view_own','parts_invoice.view_own']),
 ('CUSTOMER', ARRAY['crash.report','crash.view_own','price.view_customer'])
) AS m(r, ps), unnest(ps) AS p
ON CONFLICT DO NOTHING;
COMMIT;
