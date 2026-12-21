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
COMMIT;
