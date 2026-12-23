# Dhaksha CRM packages for download

Install steps for the server: `infra/README.md` on branch `claude/phase2-backend`.

| File | What | sha256 |
|---|---|---|
| `dhaksha-crm-server_1.6.1_amd64.deb` | Server for Ubuntu 22.04+ / Debian 12+ (x86-64), with the browser version. Update: `sudo apt install -y -o Dpkg::Options::=--force-confold ./dhaksha-crm-server_1.6.1_amd64.deb` | `984816b492d297dfd1699926fb63d75130acb50cd59a352f734beb90c2c517bf` |
| `dhaksha-crm_1.0.7_amd64.deb` | Application for Ubuntu 24.04+ (x86-64): `sudo apt install ./dhaksha-crm_1.0.7_amd64.deb` | `42d92daafa995554466b515989956c571804248454d19fc9e5dba238c1781025` |

Version 1.6.1 / 1.0.7: a parts request that a dealer has sent reads "Pending" for Dhaksha and "Submitted" for the dealer.
This server package carries no workbooks. Earlier packages are in this branch's history.
