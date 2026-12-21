# Hosting the Dhaksha CRM server

The server is one Linux service with its own port and its own PostgreSQL database. It can share a
machine with other services (Dhaksha Live, Dhaksha Inventory): nothing of theirs is touched and
nothing has to be stopped. Dhaksha Inventory keeps its port (8080 by default) and its SQLite file;
the CRM uses port **8470** and the PostgreSQL database `crm`.

No password is stored anywhere: the service runs as the system user `dhakshacrm` and reaches the
local PostgreSQL through its socket, where PostgreSQL recognises that user without a password.
(With Amazon RDS instead of a local database, the password comes from `CRM_DB_PASSWORD` or
`--db-password-file`, fetched from AWS Secrets Manager; see `backend/README.md`.)

## What the machine needs

- Ubuntu 22.04 or newer, or Debian 12 or newer, on a 64-bit Intel/AMD processor (`uname -m` says
  `x86_64`). An ARM machine (`aarch64`) needs a package built for ARM.
- About 300 MB of free memory and 1 GB of disk for a start.
- A free TCP port (8470, or another one).

Check first, and keep the output:

```bash
lsb_release -ds; uname -m; free -h; df -h /
sudo ss -ltnp          # which ports are in use, and by what
```

## Install (about five minutes)

1. Copy the package to the machine (from the computer that has the file and the SSH key):

   ```bash
   scp -i your-key.pem dhaksha-crm-server_1.0.0_amd64.deb ubuntu@SERVER-ADDRESS:
   ```

2. On the machine:

   ```bash
   sudo apt update
   sudo apt install ./dhaksha-crm-server_1.0.0_amd64.deb     # also installs PostgreSQL if it is missing
   sudo dhaksha-crm-server setup
   ```

   `setup` creates the database role and the database, loads the tables, roles and permissions,
   starts the service and prints the **one-time setup code**. It refuses to continue when the port
   is taken; then set another `PORT` in `/etc/default/dhaksha-crm-server` and run it again.
   Running it twice is harmless: an existing database is left as it is.

3. Open the port in AWS: *EC2 → Instances → the instance → Security → Security group → Edit
   inbound rules → Add rule*: Custom TCP, port `8470`. For a first test set the source to *My IP*
   rather than everyone.

4. Test from any computer: `http://SERVER-ADDRESS:8470/api/health` in a browser answers
   `{"ok":true,"service":"dhaksha-crm"}`.

5. First super admin: open `http://SERVER-ADDRESS:8470` in a browser (the server publishes the
   browser version of the application there), or start the Dhaksha CRM application and type
   `SERVER-ADDRESS:8470` as the server address. Choose *Create an account*, tick *I am setting up
   the first administrator* and fill in the setup code. The code stops working once a
   super admin exists. Everyone else creates an account and is approved by an administrator.

## Day to day

```bash
dhaksha-crm-server status            # running? which port?
sudo dhaksha-crm-server logs         # latest messages
sudo dhaksha-crm-server setup-code   # the setup code again (while no super admin exists)
sudo systemctl restart dhaksha-crm-server
sudo -u postgres pg_dump -Fc crm > crm-$(date +%F).dump     # backup; copy it off the machine
```

Part photos from Dhaksha Inventory on the same machine (after the price list is loaded, so the materials exist):

```bash
sudo dhaksha-crm-server import-inventory-images          # reads /var/lib/dhaksha-inventory/dhaksha_inventory.db
```

It copies each uploaded photo to the CRM material with the same material code, leaves Inventory untouched, and says
how many were copied. Materials that already have a photo keep it.

An update is `sudo apt install -o Dpkg::Options::=--force-confold ./dhaksha-crm-server_<new version>_amd64.deb`
(the option keeps your settings file, for example a changed port, without asking). The database is kept; what a newer
version needs in it (`database/updates.sql`, roles and permissions) is applied by the update itself. Removing the package
(`sudo apt remove dhaksha-crm-server`) stops the service and keeps the database.

## A package that brings the first batch of data

A server package can carry the two workbooks, so a new server starts with the real masters and prices and a newer
package upgrades them:

```bash
FIRST_BATCH_DIR=/secure/first-batch QT_DESKTOP=~/Qt/6.11.1/gcc_64 scripts/package_server.sh 1.6.0
```

`/secure/first-batch` holds `basic-details.xlsx` (the CRM Basic Details workbook) and `price-list.xlsx` (the Customer
Price workbook), under exactly these names. `dhaksha-crm-server setup` and every update then load them, each file once
(its checksum is recorded): the masters are added or updated, and the price list is approved at once and becomes the
list in force. A newer package with a newer workbook loads that one. On the server the files are readable only by root
and the service user.

**Such a package holds real business data (prices, customer names, drone serials).** Build it only when the place it
is downloaded from is private; never commit the workbooks; and remember that a file pushed to a git branch stays in its
history, so a repository that has carried such a package must not be made public later without removing that branch.

Download from a private GitHub repository needs a token of your own (GitHub, Settings, Developer settings, Fine-grained
tokens: only this repository, Contents = Read-only). On the server:

```bash
read -s -p "GitHub token: " T; echo
wget --header="Authorization: Bearer $T" --header="Accept: application/vnd.github.raw" -O dhaksha-crm-server.deb \
  "https://api.github.com/repos/OWNER/REPO/contents/dhaksha-crm-server_1.6.0_amd64.deb?ref=BRANCH"; unset T
sudo apt install -y -o Dpkg::Options::=--force-confold ./dhaksha-crm-server.deb
```

## HTTPS: before real use

With a bare address such as `http://15.x.x.x:8470` passwords are still never sent (key login), but
everything else, including customer data and the session token, crosses the internet readable.
Use that for a test with made-up data only.

Certificates are issued for names, so real use needs a DNS name (for example
`crm.yourcompany.in` → the static IP). Then either

- put Caddy or nginx in front (ports 80 and 443; check that Dhaksha Live does not already use
  them, or add the name to the web server that does), with `ADDRESS=127.0.0.1` in
  `/etc/default/dhaksha-crm-server`; Caddy's whole configuration is

  ```
  crm.yourcompany.in {
      reverse_proxy 127.0.0.1:8470
  }
  ```

- or give the server the certificate files itself: `EXTRA_ARGS=--cert ... --key ...`.

The applications then use `crm.yourcompany.in` as the server address.

## Build the package

```bash
source ~/emsdk/emsdk_env.sh
QT_WASM=~/Qt/6.11.1/wasm_singlethread QT_DESKTOP=~/Qt/6.11.1/gcc_64 scripts/build_web.sh    # browser version
QT_DESKTOP=~/Qt/6.11.1/gcc_64 scripts/package_server.sh [version]
```

Tested in clean Ubuntu 22.04 containers (PostgreSQL 14) with systemd: install, `setup`, first super
admin with the setup code, restart after reboot, removal keeping the data, update from 1.0.0 to 1.1.0 with a changed port, and the browser version signing in against the packaged service.
