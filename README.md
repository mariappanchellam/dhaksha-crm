# Dhaksha CRM packages for download

Install steps for the server: `infra/README.md` on branch `claude/phase2-backend`.

| File | What | sha256 |
|---|---|---|
| `dhaksha-crm-server_1.5.0_amd64.deb` | Server for Ubuntu 22.04+ / Debian 12+ (x86-64), with the browser version. Update: `sudo apt install -y -o Dpkg::Options::=--force-confold ./dhaksha-crm-server_1.5.0_amd64.deb` | `ffbb866f6830cc11866acd545c495c7fa21874a0d21df6d966e181bb55d20779` |
| `dhaksha-crm_1.0.5_amd64.deb` | Application for Ubuntu 24.04+ (x86-64): `sudo apt install ./dhaksha-crm_1.0.5_amd64.deb` | `10d3000502838faa387923ae29f983f225e127ae882a90df8ffa24b5a8ce9795` |

Version 1.5.0 / 1.0.5: the dashboard shows the materials as picture tiles; part photos can be uploaded or copied from
Dhaksha Inventory; a newer Excel updates what is loaded. Earlier packages are in this branch's history.
