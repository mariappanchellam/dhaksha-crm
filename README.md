# Dhaksha CRM packages for download

Install steps for the server: `infra/README.md` on branch `claude/phase2-backend`.

| File | What | sha256 |
|---|---|---|
| `dhaksha-crm-server_1.6.2_amd64.deb` | Server for Ubuntu 22.04+ / Debian 12+ (x86-64), with the browser version. Update: `sudo apt install -y -o Dpkg::Options::=--force-confold ./dhaksha-crm-server_1.6.2_amd64.deb` | `f7a04732e8c71437745c7b94e24f393f2f12cd9f7956964855a465bcb170541c` |
| `dhaksha-crm_1.0.7_amd64.deb` | Application for Ubuntu 24.04+ (x86-64): `sudo apt install ./dhaksha-crm_1.0.7_amd64.deb` | `42d92daafa995554466b515989956c571804248454d19fc9e5dba238c1781025` |

Server 1.6.2: the browser version arrives whole over a slow line and is downloaded only once. App 1.0.7: a sent parts request reads "Pending" for Dhaksha.
This server package carries no workbooks. Earlier packages are in this branch's history.
