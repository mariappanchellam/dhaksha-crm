# Dhaksha CRM server package

Installer of the server for Ubuntu 22.04+ / Debian 12+ (x86-64). Install steps: `infra/README.md` on branch `claude/phase2-backend`.

sha256 `689c2a39cd60e487f33ba964e096c98ceb5ebc8df5b769eb3131473b976abc82`

## Linux app

`dhaksha-crm_1.0.1_amd64.deb`: the Dhaksha CRM application for Ubuntu 24.04 or newer (x86-64). Install: `sudo apt install ./dhaksha-crm_1.0.1_amd64.deb`

sha256 `3c78455949d430a90d7123af3cc39f7b09dbf2d12533010b3c69e950a8dd1be8`

## Server 1.1.0 (with the browser version)

`dhaksha-crm-server_1.1.0_amd64.deb`: the server, now also publishing the application for the browser at its own address.
Update: `sudo apt install -y -o Dpkg::Options::=--force-confold ./dhaksha-crm-server_1.1.0_amd64.deb`

sha256 `abbd9575a6bd9a2b9531bd7246d92ac4f4f95d1fb37f01ff5b4d99fb02dc1623`

## Server 1.2.0 (dashboard with materials and prices, export on every list)

`dhaksha-crm-server_1.2.0_amd64.deb`
Update: `sudo apt install -y -o Dpkg::Options::=--force-confold ./dhaksha-crm-server_1.2.0_amd64.deb`

sha256 `aa9244a27ca9cd2fc1f9a55ceb82649f97de247e66aba4f359642d03f371d178`
