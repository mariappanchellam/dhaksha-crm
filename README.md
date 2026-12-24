# Dhaksha CRM packages for download

Install steps for the server: `infra/README.md` on branch `claude/phase2-backend`.

| File | What | sha256 |
|---|---|---|
| `dhaksha-crm-server_1.7.3_amd64.deb` | Server for Ubuntu 22.04+ / Debian 12+ (x86-64), with the browser version. Update: `sudo apt install -y -o Dpkg::Options::=--force-confold ./dhaksha-crm-server_1.7.3_amd64.deb` | `230274ce74ed9f01e7876dce551e77922425bfd054f61e7ce4076d6d1e3ef0f9` |
| `dhaksha-crm_1.0.8_amd64.deb` | Application for Ubuntu 24.04+ (x86-64): `sudo apt install ./dhaksha-crm_1.0.8_amd64.deb` | `fe54e48d4e5e84225ea2623b754a50871f066726ae2a2d0be9499dcd783d17b3` |

Server 1.7.3, application 1.0.8: parts invoices (Dhaksha's tax invoice to a dealer for bought parts, raised by the super admin from a
parts request); the super admin approves, rejects and dispatches parts requests; the inventory manager role is removed; the browser version starts in a browser without WebGL and says why it stopped. This server package carries no workbooks.
Earlier packages are in this branch's history.
