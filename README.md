# Dhaksha CRM packages for download

Install steps for the server: `infra/README.md` on branch `claude/phase2-backend`.

| File | What | sha256 |
|---|---|---|
| `dhaksha-crm-server_1.6.0_amd64.deb` | Server for Ubuntu 22.04+ / Debian 12+ (x86-64), with the browser version. Update: `sudo apt install -y -o Dpkg::Options::=--force-confold ./dhaksha-crm-server_1.6.0_amd64.deb` | `85e4783d816daae5f8e3104eec289f28b88a73f92f17a8885f030381ae9087f2` |
| `dhaksha-crm_1.0.6_amd64.deb` | Application for Ubuntu 24.04+ (x86-64): `sudo apt install ./dhaksha-crm_1.0.6_amd64.deb` | `dfeb9d2eff19f2901eeab38dfdffcbad10e74a89d9d4309d5f59a9fb7789ea49` |

Version 1.6.0 / 1.0.6: dashboard with key figures, a graph of the last 14 days and the materials as picture tiles; an
administrator sets a material's photo by tapping it. This server package carries no workbooks.
Earlier packages are in this branch's history.
