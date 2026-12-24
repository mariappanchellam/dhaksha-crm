-- Grants for the database role the API server connects as. Load after schema.sql.
--   psql -d crm -v ON_ERROR_STOP=1 -v api_role=crm_api -f database/api_role.sql
-- The role itself is created by the database administrator (CREATE ROLE crm_api LOGIN ...);
-- its password never goes into this repository.
--
-- Why a separate role: PostgreSQL does not apply row-level security to the owner of a
-- table or to a superuser. The dealer isolation in schema.sql therefore only works when
-- the API connects as a role that owns nothing. The server refuses to start otherwise.
\set ON_ERROR_STOP on
BEGIN;
GRANT USAGE ON SCHEMA crm TO :"api_role";
GRANT SELECT, INSERT, UPDATE ON ALL TABLES IN SCHEMA crm TO :"api_role";
GRANT USAGE, SELECT ON ALL SEQUENCES IN SCHEMA crm TO :"api_role";

-- Rows the API may delete: expired sessions, role assignments, lines of a DRAFT document.
GRANT DELETE ON crm.refresh_tokens, crm.user_roles, crm.component_images,
                crm.invoice_components, crm.invoice_service_charges, crm.invoice_allowances,
                crm.inspection_findings, crm.parts_request_lines TO :"api_role";

-- Append-only ledgers: no UPDATE even before the triggers are reached.
REVOKE UPDATE ON crm.payment_transactions, crm.inventory_transactions, crm.audit_logs,
                 crm.approval_records, crm.invoice_approved_amounts, crm.invoice_sla_events,
                 crm.crash_status_history FROM :"api_role";
-- Roles and permissions are changed by a reviewed SQL file (seed_roles.sql), not by the API.
-- Parts invoice lines and payments are written once.
REVOKE UPDATE ON crm.parts_invoice_lines, crm.parts_invoice_payments FROM :"api_role";
REVOKE INSERT, UPDATE ON crm.roles, crm.permissions, crm.role_permissions FROM :"api_role";
COMMIT;
