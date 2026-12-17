# PyInstaller spec: the rebuild kit as a desktop app (Windows .exe folder, macOS .app). Tool only: no game data inside.
# Build: pyinstaller --noconfirm app.spec   (run from the repo root)
import os, glob
from PyInstaller.utils.hooks import collect_all
root = os.path.abspath(".")
datas = [("kit/rebuild.py", "kit"), ("kit/pbp.py", "kit"), ("kit/fetch_tools.py", "kit"), ("pipeline", "pipeline"),
         ("recipe", "recipe"), ("prebuilt", "prebuilt"), ("tools/AssetRipper", "tools/AssetRipper")]   # run kit/fetch_tools.py first
binaries, hidden = [], [os.path.splitext(os.path.basename(p))[0] for p in glob.glob("pipeline/*.py")]
for pkg in ("UnityPy", "pygltflib", "PIL", "numpy"):
    d, b, h = collect_all(pkg); datas += d; binaries += b; hidden += h
for opt in ("fmod_toolkit", "texture2ddecoder", "etcpak", "astc_encoder", "fsb5", "archspec", "brotli", "lz4", "pyfmodex"):
    try:
        d, b, h = collect_all(opt); datas += d; binaries += b; hidden += h
    except Exception:
        pass
import importlib.util
for pkg in ("fmod_toolkit", "pyfmodex"):                     # ship whole package folders (fmod_toolkit carries fmod.dll / .dylib)
    spec = importlib.util.find_spec(pkg)
    if spec and spec.submodule_search_locations:
        datas.append((list(spec.submodule_search_locations)[0], pkg)); hidden.append(pkg)
a = Analysis(["kit/rebuild_gui.pyw"], pathex=[os.path.join(root, "kit"), os.path.join(root, "pipeline")], datas=datas,
             binaries=binaries, hiddenimports=hidden + ["rebuild", "pbp", "fetch_tools", "tkinter"], excludes=["matplotlib", "scipy", "pandas"])
pyz = PYZ(a.pure)
exe = EXE(pyz, a.scripts, [], exclude_binaries=True, name="PSP Port Rebuild Kit", console=False, upx=False)
coll = COLLECT(exe, a.binaries, a.datas, name="PSP Port Rebuild Kit", upx=False)
app = BUNDLE(coll, name="PSP Port Rebuild Kit.app", bundle_identifier="local.psp-port-rebuild-kit")
