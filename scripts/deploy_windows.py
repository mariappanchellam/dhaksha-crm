#!/usr/bin/env python3
"""Collects everything the Windows application needs next to dhaksha_crm.exe.

Does on Linux what windeployqt does on Windows: copies the Qt DLLs the program and its plug-ins
really import (found with objdump), the platform and TLS plug-ins, the QML modules the user
interface uses, and the MinGW runtime the program was built with.

  deploy_windows.py <dhaksha_crm.exe> <Qt Windows kit, e.g. ~/Qt/6.11.1/mingw_64> <output folder>
"""
import glob, os, shutil, subprocess, sys

exe, kit, out = sys.argv[1], sys.argv[2], sys.argv[3]
OBJDUMP = "x86_64-w64-mingw32-objdump"
# The MinGW runtime of the compiler that built the program (newer than, and compatible with, the one Qt was built with).
gcc_dir = os.path.dirname(subprocess.run(["x86_64-w64-mingw32-g++-posix", "-print-file-name=libstdc++-6.dll"], capture_output=True, text=True, check=True).stdout.strip())
sysroot_lib = "/usr/x86_64-w64-mingw32/lib"
search = [gcc_dir, sysroot_lib, os.path.join(kit, "bin")]

PLUGINS = ["platforms/qwindows.dll", "tls/qschannelbackend.dll",   # the window system and HTTPS
           "imageformats/qsvg.dll", "imageformats/qjpeg.dll"]       # pictures of materials
QML_DIRS = ["QtCore", "QtQml", "QtQuick/Controls/Material", "QtQuick/Controls/Basic", "QtQuick/Controls/impl", "QtQuick/Layouts", "QtQuick/Templates", "QtQuick/Window"]
QML_FILES = ["QtQuick/qmldir", "QtQuick/qtquick2plugin.dll", "QtQuick/plugins.qmltypes", "QtQuick/Controls/qmldir", "QtQuick/Controls/qtquickcontrols2plugin.dll", "QtQuick/Controls/plugins.qmltypes"]


def imports(path):
    text = subprocess.run([OBJDUMP, "-p", path], capture_output=True, text=True).stdout
    return [line.split("DLL Name:")[1].strip() for line in text.splitlines() if "DLL Name:" in line]


def copy(src, dst):
    os.makedirs(os.path.dirname(dst), exist_ok=True)
    shutil.copy2(src, dst)


if os.path.isdir(out):
    shutil.rmtree(out)
os.makedirs(out)
copy(exe, os.path.join(out, os.path.basename(exe)))
for p in PLUGINS:
    src = os.path.join(kit, "plugins", p)
    if os.path.exists(src):
        copy(src, os.path.join(out, p))
for d in QML_DIRS:
    shutil.copytree(os.path.join(kit, "qml", d), os.path.join(out, "qml", d), ignore=shutil.ignore_patterns("*.pdb", "*.debug", "designer"))
for f in QML_FILES:
    src = os.path.join(kit, "qml", f)
    if os.path.exists(src):
        copy(src, os.path.join(out, "qml", f))

# every DLL that the copied binaries import, and theirs, until nothing new turns up
todo = [os.path.join(root, f) for root, _, files in os.walk(out) for f in files if f.lower().endswith((".exe", ".dll"))]
seen = set(os.path.basename(p).lower() for p in todo)
missing = set()
while todo:
    for name in imports(todo.pop()):
        if name.lower() in seen:
            continue
        seen.add(name.lower())
        for folder in search:
            src = os.path.join(folder, name)
            if os.path.exists(src):
                dst = os.path.join(out, name)
                copy(src, dst)
                todo.append(dst)
                break
        else:
            missing.add(name)   # part of Windows itself (kernel32.dll, d3d11.dll, ...)
not_windows = sorted(m for m in missing if m.lower().startswith(("qt6", "lib")))
if not_windows:
    sys.exit("missing libraries: " + ", ".join(not_windows))
with open(os.path.join(out, "qt.conf"), "w") as conf:
    conf.write("[Paths]\nPrefix = .\nPlugins = .\nQmlImports = qml\n")
size = sum(os.path.getsize(os.path.join(r, f)) for r, _, fs in os.walk(out) for f in fs)
print(f"{out}: {sum(len(fs) for _, _, fs in os.walk(out))} files, {size / 1e6:.1f} MB")
