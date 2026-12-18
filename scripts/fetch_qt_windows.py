#!/usr/bin/env python3
"""Downloads the Qt for Windows (MinGW) kit of the given version into <out>/<version>/mingw_64.
aqtinstall 3.3 cannot fetch the Windows kits of Qt 6.11 (new repository layout), so this reads the repository itself."""
import hashlib, os, subprocess, sys, urllib.request, xml.etree.ElementTree as ET
version, out = sys.argv[1], sys.argv[2]
tag = "qt6_" + version.replace(".", "")
base = f"https://download.qt.io/online/qtsdkrepository/windows_x86/desktop/{tag}/{tag}_mingw/"
root = ET.fromstring(urllib.request.urlopen(base + "Updates.xml", timeout=60).read())
want = ("qtbase", "qtdeclarative", "qtsvg", "qttools")
kit = os.path.join(out, version, "mingw_64")
os.makedirs(kit, exist_ok=True)
for pkg in root.iter("PackageUpdate"):
    name = pkg.findtext("Name")
    if not name.endswith(".win64_mingw") or name.count(".") != 3:
        continue
    ver = pkg.findtext("Version")
    for archive in pkg.findtext("DownloadableArchives").split(","):
        archive = archive.strip()
        if not archive.startswith(want):
            continue
        url = f"{base}{name}/{ver}{archive}"
        local = os.path.join(kit, archive)
        print("fetch", archive, flush=True)
        urllib.request.urlretrieve(url, local)
        sha = urllib.request.urlopen(url + ".sha1", timeout=60).read().decode().split()[0]
        if hashlib.sha1(open(local, "rb").read()).hexdigest() != sha:
            sys.exit("checksum mismatch: " + archive)
        subprocess.run([sys.executable, "-m", "py7zr", "x", local, kit], check=True, stdout=subprocess.DEVNULL)
        os.remove(local)
print("done:", kit)
