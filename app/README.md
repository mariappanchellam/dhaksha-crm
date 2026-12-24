# Dhaksha CRM app (Android, Windows, Linux and the browser)

One Qt Quick application, built from the same source for Android phones and for
Windows and Linux desktops, and for the browser (WebAssembly), where the server publishes it at its own address. It talks to the
server in `backend/` and to nothing else.

What a person sees depends on their permissions from the server: the menu is
built from them, and the server checks every request again. The app holds no
business rules of its own.

| Screen | Who typically uses it |
|---|---|
| Dashboard: for roles with reports, key figures (open crashes, open invoices, past day 15, money approved and not paid, days to payment ...), a graph of the last 14 days, invoices by day count, crashes and invoices by status, money pending by dealer; for everyone who may see prices, the materials as picture tiles or a list (searchable; each role sees only the prices it may) | Everyone who may see prices |
| Crashes, crash page with next-step buttons, report a crash, inspection | Customer, dealer, Chennai CRM and service |
| Stock, parts requests, dispatches and receipts | Dealer, inventory |
| Parts invoices: Dhaksha's tax invoice to a dealer for bought parts, raised from the parts request by the super admin; payments; printable page | Super admin; dealer admin and accounts (own), Chennai finance, inventory, management (read) |
| Invoices (lines, submit, verify, approve, revisions), payments | Dealer accounts, service, finance |
| Price list, masters, users and registrations | Chennai roles, admin |
| Notifications, my account | Everyone |

Every list screen and the dashboard's materials list have an **Export** button: the rows on the screen are
saved as a CSV file that Excel opens (a download in the browser, the Downloads folder on a computer, the app's
own Download folder on Android). It holds only what the server sent to that person.

**Price list from Excel.** An administrator or inventory manager (permission `price.manage`) opens *Masters, Price lists, Load Excel*,
chooses the price list workbook (`.xlsx`, or its CSV export), sees how many materials it holds and which rows are left
out and why, loads it as a draft and approves it. The workbook is the one also loaded into Dhaksha Inventory: columns
*Material*, *Material Description*, *Dealer Price (DP)*, *GST Rate*, *Dealer margin (DM)* or *Customer Basic price*,
and optionally *HSN*, *MRP*, *Activity Reference*, *hours*. `app/tests/sample_price_list.xlsx` is a made-up example.

**Masters from Excel.** An administrator (permission `master.manage`) opens *Masters, Load Excel* and chooses the
*CRM Basic Details* workbook: sheets *Model Types*, *SP Name* (service partners become dealers, with all their SAP
codes), *Model Details* (drones and their customers) and *Engineer Master*. The dialog counts what is new, what would be
changed, what is already known and what is left out and why.
`app/tests/sample_basic_details.xlsx` is a made-up example.

**Pictures of materials.** The dashboard shows the materials as picture tiles (or as a list), as Dhaksha Inventory
does. A material without a photo shows a drawn illustration. An administrator sets or replaces a photo by tapping the
material's tile on the dashboard, or its row under *Masters, Components* (which also shows a thumbnail and can remove the
photo). JPEG or PNG, up to 2 MB. Photos already uploaded in Dhaksha Inventory are copied on the
server with `sudo dhaksha-crm-server import-inventory-images` (see `infra/README.md`).

**A newer Excel updates what is loaded.** A newer price list workbook becomes a new price list that replaces the one
in force once approved. A newer Basic Details workbook adds what is new and updates a known drone (model, customer,
invoice date, warranty) and a known customer's kind where the file says something else; the dialog shows the counts first.

## Sign-in and what is kept on the device

- Sign-in is the server's key login: the password is turned into a key pair on
  the device and only a signature goes to the server. The password is never
  sent or stored.
- Kept on the device: the server address, the user's **public** key and profile,
  a copy of the last answers to read requests, and the outbox. No password,
  token or private key is written to disk; the app carries no AWS keys or
  database passwords.
- **Offline:** a person who has signed in on this device before can open the
  app without a connection (the password is checked against the remembered
  public key) and sees the last copies, marked as such. Crash reports and
  inspections written offline wait in the outbox and are sent, once only
  (`clientRef`), when the server is reachable. Everything else needs a
  connection.

## Build

Needs Qt 6.11 (Quick, QuickControls2, Network) and CMake.

```sh
# Desktop (Linux, or Windows with Qt's own kit)
cmake -S app -B build/app -DCMAKE_PREFIX_PATH=/path/to/Qt/6.11.1/gcc_64
cmake --build build/app
build/app/dhaksha_crm

# Android APK (arm64, Android 9 and later). Needs the Android SDK, NDK and a JDK.
# Signing: QT_ANDROID_KEYSTORE_PATH, _ALIAS and _STORE_PASS point at a keystore kept OUTSIDE the repository.
QT_ANDROID=~/Qt/6.11.1/android_arm64_v8a QT_DESKTOP=~/Qt/6.11.1/gcc_64 scripts/build_android.sh

# Windows installer, cross-built on Linux with MinGW-w64 and NSIS
python3 scripts/fetch_qt_windows.py      # once: Qt's MinGW kit for Windows
scripts/build_windows.sh                 # DhakshaCRM-Setup.exe and a zip
scripts/test_windows_installer.sh        # installs, runs and removes it under Wine

# Browser version: needs Qt's WebAssembly kit and Emscripten 4.0.7. The server publishes build/web with --web-root,
# and scripts/package_server.sh puts it into the server installer.
source ~/emsdk/emsdk_env.sh
QT_WASM=~/Qt/6.11.1/wasm_singlethread QT_DESKTOP=~/Qt/6.11.1/gcc_64 scripts/build_web.sh
node app/tests/web_test.js http://127.0.0.1:8090 crm test-password-1234      # Chromium (Playwright) against the demo server
python3 app/tests/slow_download_test.py http://127.0.0.1:8090 build/web 100   # the browser version arrives whole over a slow line
node app/tests/web_price_test.js http://127.0.0.1:8090 inv test-password-1234 app/tests/sample_price_list.xlsx   # Excel price list in the browser

# Linux packages (x86-64): a .deb and a tar.gz with install.sh. Needs patchelf and dpkg-deb.
QT_DESKTOP=~/Qt/6.11.1/gcc_64 scripts/build_linux.sh
scripts/test_linux_packages.sh build/DhakshaCRM-linux-x64.tar.gz build/dhaksha-crm_1.0.1_amd64.deb
```

Each script lists its settings at the top. Build folders and `out/` are ignored by git. **Android updates install only when signed with the same key as the
first install, so the keystore must be kept safe and never committed.**

The Windows installer installs for the current user (no administrator rights),
asks for the server address and stores it. Silent install:
`DhakshaCRM-Setup.exe /S /SERVER=crm.example.in`. It installs the application
only; the server and its database are set up separately (`backend/README.md`).

The Linux packages carry Qt with them and work on X11 and Wayland desktops.

- `.deb` (Debian, Ubuntu): `sudo apt install ./dhaksha-crm_1.0.1_amd64.deb`; adds a menu entry and
  the command `dhaksha-crm`. The server address is typed on the sign-in page.
- `tar.gz` (any distribution): unpack and run `./install.sh [server address]`; installs for the
  current user under `~/.local/opt/dhaksha-crm`. `install.sh --remove` removes it.

They need a C library at least as new as the build machine's (built on Ubuntu 24.04: glibc 2.38,
so Ubuntu 24.04, Debian 13, Fedora 39 or later). Build on an older system for older ones.

In the browser there is no server address to type (it is the address of the page), nothing is kept
when the tab is closed except the remembered public key, and nothing is queued offline: a crash
report needs a connection there. The first visit downloads about 9 MB.

## Tests

```sh
# A server with made-up data (needs PostgreSQL and the built backend)
python3 app/tests/demo_data.py --build build/backend --pg-port 5432

# Opens every screen as every role, walks one crash from report to payment,
# checks offline use; fails on any QML warning
QT_QPA_PLATFORM=offscreen build/app/crm_ui_test --server http://127.0.0.1:8090 \
  --users admin,crm,svc,inv,fin,dealer,tech,acc,farmer --walk DEMO0003
```

Test videos: add `--frames frames/` to the `crm_ui_test` line (one picture per check), then
`python3 app/tests/make_videos.py frames/ videos/` makes one video per test case and `videos/test_cases.md`.
`web_test.js` records a real browser video when given a mode (`desktop` or `phone`) and a video folder.

`dhaksha_crm --selftest <file>` checks that the interface loads and HTTPS is
available; the installer test uses it.

## Not in this version

Photos and other attachments, push notifications, device keys and signed
approvals, GPS capture, editing of masters beyond adding and
SLA policy editing. The server has the operations for several of these; the
screens are not built yet. The icon is a placeholder, not the Dhaksha logo.
