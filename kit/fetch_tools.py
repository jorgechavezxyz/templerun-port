"""Download the AssetRipper build the kit uses into tools/AssetRipper (bundled into the desktop apps by CI; run it once
when using the kit from source). Pinned to 2.0.0: the version the reference build (recipe/expected.json) was made with.
AssetRipper is GPL-3.0 (https://github.com/AssetRipper/AssetRipper); its license is stored next to it.
Usage: python kit/fetch_tools.py [--platform win_x64|mac_arm64|mac_x64|linux_x64]"""
import argparse, io, os, platform, shutil, stat, sys, tarfile, urllib.request, zipfile

VERSION = "2.0.0"
BASE = f"https://github.com/AssetRipper/AssetRipper/releases/download/{VERSION}/"
LICENSE = f"https://raw.githubusercontent.com/AssetRipper/AssetRipper/{VERSION}/License.md"
ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

def host_platform():
    m = platform.machine().lower(); arm = m in ("arm64", "aarch64")
    if sys.platform == "win32": return "win_arm64" if arm else "win_x64"
    if sys.platform == "darwin": return "mac_arm64" if arm else "mac_x64"
    return "linux_arm64" if arm else "linux_x64"

def fetch(plat, dest=os.path.join(ROOT, "tools", "AssetRipper")):
    name = f"AssetRipper_{plat}." + ("zip" if plat.startswith("win") else "tar.xz")
    print("downloading", name)
    data = urllib.request.urlopen(BASE + name, timeout=600).read()
    shutil.rmtree(dest, ignore_errors=True); os.makedirs(dest)
    if name.endswith(".zip"):
        zipfile.ZipFile(io.BytesIO(data)).extractall(dest)
    else:
        with tarfile.open(fileobj=io.BytesIO(data), mode="r:xz") as t: t.extractall(dest, filter="data")
    try:
        lic = urllib.request.urlopen(LICENSE, timeout=120).read()
    except Exception:
        lic = b"AssetRipper is licensed under GPL-3.0: https://github.com/AssetRipper/AssetRipper\n"
    open(os.path.join(dest, "AssetRipper-LICENSE.md"), "wb").write(lic)
    open(os.path.join(dest, "VERSION.txt"), "w").write(f"AssetRipper {VERSION} ({plat}) from {BASE}{name}\n")
    exe = find(dest)
    if exe and not plat.startswith("win"): os.chmod(exe, os.stat(exe).st_mode | stat.S_IXUSR | stat.S_IXGRP | stat.S_IXOTH)
    print("ok:", exe)
    return exe

def find(dest=os.path.join(ROOT, "tools", "AssetRipper")):
    for r, _, fs in os.walk(dest):
        for f in fs:
            if f in ("AssetRipper.GUI.Free.exe", "AssetRipper.GUI.Free"): return os.path.join(r, f)
    return None

if __name__ == "__main__":
    ap = argparse.ArgumentParser(); ap.add_argument("--platform", default=host_platform()); a = ap.parse_args()
    fetch(a.platform)
