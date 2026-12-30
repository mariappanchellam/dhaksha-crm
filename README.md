# Dhaksha CRM packages for download

Install steps for the server: `infra/README.md` on branch `claude/phase2-backend`.

| File | What | sha256 |
|---|---|---|
| `dhaksha-crm-server_1.7.4_amd64.deb` | Server for Ubuntu 22.04+ / Debian 12+ (x86-64), with the browser version. Update: `sudo apt install -y -o Dpkg::Options::=--force-confold ./dhaksha-crm-server_1.7.4_amd64.deb` | `7f5f7ef842aedf5e62dea0991bb20c49cd8db9000419066d957eeaa341364157` |
| `dhaksha-crm_1.0.9_amd64.deb` | Application for Ubuntu 24.04+ (x86-64): `sudo apt install ./dhaksha-crm_1.0.9_amd64.deb` | `d1808bfdb323a9dc70a2e6850f0f94361bc27a03254897635e1cd782cf0dea69` |

Server 1.7.4, application 1.0.9: the price list shows one small box per product. This server package carries no workbooks.
Earlier packages are in this branch's history.
