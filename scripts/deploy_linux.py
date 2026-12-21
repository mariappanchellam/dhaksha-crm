#!/usr/bin/env python3
"""Collects everything the Linux application needs into one folder.

Copies the program, the Qt libraries it and its plug-ins really load (found with ldd), the plug-ins
for X11 and Wayland, HTTPS and keyboard input, the QML modules the user interface uses, and the small
X11 helper libraries that not every desktop has. Libraries that belong to the system (C library,
graphics drivers, fonts, OpenSSL) are left to the system and printed at the end.

  deploy_linux.py <dhaksha_crm> <Qt desktop kit, e.g. ~/Qt/6.11.1/gcc_64> <output folder>
"""
import glob, os, shutil, subprocess, sys

exe, kit, out = sys.argv[1], os.path.realpath(sys.argv[2]), sys.argv[3]
PLUGIN_DIRS = ["platforms/libqxcb.so", "platforms/libqwayland.so", "platforms/libqoffscreen.so", "xcbglintegrations",
               "wayland-shell-integration", "wayland-decoration-client", "wayland-graphics-integration-client",
               "tls/libqopensslbackend.so", "platforminputcontexts", "platformthemes/libqxdgdesktopportal.so",
               "imageformats/libqsvg.so", "imageformats/libqjpeg.so"]   # pictures of materials
QML_DIRS = ["QtCore", "QtQml", "QtQuick/Controls/Material", "QtQuick/Controls/Basic", "QtQuick/Controls/impl", "QtQuick/Layouts", "QtQuick/Templates", "QtQuick/Window"]
QML_FILES = ["QtQuick/qmldir", "QtQuick/libqtquick2plugin.so", "QtQuick/plugins.qmltypes", "QtQuick/Controls/qmldir", "QtQuick/Controls/libqtquickcontrols2plugin.so", "QtQuick/Controls/plugins.qmltypes"]
# Taken along although they are not Qt's: helper libraries that many desktops do not install.
BUNDLE = ("libxcb-cursor.", "libxcb-icccm.", "libxcb-util.", "libxcb-image.", "libxcb-keysyms.", "libxcb-render-util.", "libxcb-xkb.", "libxkbcommon-x11.")


def copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)


def needs(path):
    env = dict(os.environ, LD_LIBRARY_PATH=os.path.join(kit, "lib"))
    text = subprocess.run(["ldd", path], capture_output=True, text=True, env=env).stdout
    found = {}
    for line in text.splitlines():
        parts = line.split()
        if len(parts) >= 3 and parts[1] == "=>":
            found[parts[0]] = None if parts[2] == "not" else parts[2]
    return found


if os.path.isdir(out):
    shutil.rmtree(out)
os.makedirs(out)
copy(exe, os.path.join(out, "dhaksha_crm"))
for p in PLUGIN_DIRS:
    src = os.path.join(kit, "plugins", p)
    if os.path.isdir(src):
        shutil.copytree(src, os.path.join(out, "plugins", p), ignore=shutil.ignore_patterns("*.debug"))
    elif os.path.exists(src):
        copy(src, os.path.join(out, "plugins", p))
for d in QML_DIRS:
    shutil.copytree(os.path.join(kit, "qml", d), os.path.join(out, "qml", d), ignore=shutil.ignore_patterns("*.debug", "designer"))
for f in QML_FILES:
    copy(os.path.join(kit, "qml", f), os.path.join(out, "qml", f))

todo = [os.path.join(root, f) for root, _, files in os.walk(out) for f in files if f == "dhaksha_crm" or ".so" in f]
seen, system, missing = set(), set(), set()
while todo:
    for name, path in needs(todo.pop()).items():
        if name in seen:
            continue
        seen.add(name)
        if path is None:
            missing.add(name)
        elif os.path.realpath(path).startswith(kit + os.sep) or name.startswith(BUNDLE):
            dst = os.path.join(out, "lib", name)
            copy(os.path.realpath(path), dst)
            todo.append(dst)
        else:
            system.add(name)
if missing:
    sys.exit("libraries not found on this machine: " + ", ".join(sorted(missing)))
# The program looks for its libraries beside itself; the bundled helper libraries look beside themselves.
subprocess.run(["patchelf", "--set-rpath", "$ORIGIN/lib", os.path.join(out, "dhaksha_crm")], check=True)
for lib in glob.glob(os.path.join(out, "lib", "*")):
    if os.path.basename(lib).startswith(BUNDLE):
        subprocess.run(["patchelf", "--set-rpath", "$ORIGIN", lib], check=True)
with open(os.path.join(out, "qt.conf"), "w") as conf:
    conf.write("[Paths]\nPrefix = .\nPlugins = plugins\nQmlImports = qml\n")
size = sum(os.path.getsize(os.path.join(r, f)) for r, _, fs in os.walk(out) for f in fs)
print(f"{out}: {sum(len(fs) for _, _, fs in os.walk(out))} files, {size / 1e6:.1f} MB")
print("left to the system: " + " ".join(sorted(system)))
