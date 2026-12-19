# Dhaksha CRM packages for download

Install steps for the server: `infra/README.md` on branch `claude/phase2-backend`.

| File | What | sha256 |
|---|---|---|
| `dhaksha-crm-server_1.3.0_amd64.deb` | Server for Ubuntu 22.04+ / Debian 12+ (x86-64), with the browser version. Update: `sudo apt install -y -o Dpkg::Options::=--force-confold ./dhaksha-crm-server_1.3.0_amd64.deb` | `0dd691dafc01adb783a6ee843bd604f232f8ea6e44f70dc84eb69148f502cce8` |
| `dhaksha-crm_1.0.3_amd64.deb` | Application for Ubuntu 24.04+ (x86-64): `sudo apt install ./dhaksha-crm_1.0.3_amd64.deb` | `29c010c15d787d8978479750d8d9c9df0a294df324725738360187c479a39183` |

Version 1.3.0 / 1.0.3: dashboard with materials and prices, Export on every list, price list loaded from the Excel workbook.
Earlier packages are in this branch's history.
