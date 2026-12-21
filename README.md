# Dhaksha CRM packages for download

Install steps for the server: `infra/README.md` on branch `claude/phase2-backend`.

| File | What | sha256 |
|---|---|---|
| `dhaksha-crm-server_1.4.0_amd64.deb` | Server for Ubuntu 22.04+ / Debian 12+ (x86-64), with the browser version. Update: `sudo apt install -y -o Dpkg::Options::=--force-confold ./dhaksha-crm-server_1.4.0_amd64.deb` | `1c1c91ac42d9300106f6068c965d041f6bfedb9b6100dd58d3b74e0221f9a02c` |
| `dhaksha-crm_1.0.4_amd64.deb` | Application for Ubuntu 24.04+ (x86-64): `sudo apt install ./dhaksha-crm_1.0.4_amd64.deb` | `5c3578d88379feb26cd3660508e98ebdb8b4f98269bbe5fa6e7ea3baa71e4d01` |

Version 1.4.0 / 1.0.4: the administrator sees prices and loads and approves the price list; drones, customers,
service partners and engineers are loaded from the Basic Details workbook (Masters, Load Excel).
Earlier packages are in this branch's history.
