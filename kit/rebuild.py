"""Builds the Temple Run PSP port from your own APKs.

Takes the two APKs, extracts their assets with the bundled AssetRipper, runs every converter in pipeline/ in the order
they were first used, checks each output against recipe/expected.json (hashes of the verified build), packs, and packs
the EBOOT from the prebuilt game program (prebuilt/). The repo holds code and recipes only; every game asset comes from
your APKs at build time.

CLI:  python kit/rebuild.py --apk108 <1.0.8 apk> --apk16 <1.6.x apk>
                            [--out <dir>] [--work <dir>] [--pic1 <png>] [--clean]
The UI (kit/rebuild_gui.pyw) drives the same Builder.
"""
import argparse, concurrent.futures, glob, hashlib, io, json, os, shutil, socket, subprocess, sys, threading, time, urllib.parse, urllib.request, zipfile

FROZEN = getattr(sys, "frozen", False)                       # packaged app (PyInstaller): files are in sys._MEIPASS
KIT = os.path.join(sys._MEIPASS, "kit") if FROZEN else os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(KIT)
def _home():                                                 # writable: work/, out/, settings, save-backups
    new, old = (os.path.join(os.path.expanduser("~"), n) for n in ("TempleRunPort", "PSPPortRebuildKit"))
    return old if os.path.isdir(old) and not os.path.exists(new) else new   # keep using a folder from before the rename
HOME = _home() if FROZEN else ROOT
IS_WIN = sys.platform == "win32"
NOWIN = getattr(subprocess, "CREATE_NO_WINDOW", 0)
PIPE = os.path.join(ROOT, "pipeline")
RECIPE = os.path.join(ROOT, "recipe")
sys.path.insert(0, PIPE); sys.path.insert(0, KIT)

DONE = ".kit_done"                                            # marker: written when an unpack / export finished
UI_FILES = ("ui.ptex", "ui.tbl", "store.ptex", "hud.ptex", "hud.tbl", "fx.ptex", "fx.pfx", "pk.ptex", "pk.pfx")


class BuildError(Exception):
    pass


# ---------------------------------------------------------------------- APK identification (used by the build and the UI)
KNOWN_APKS = {"299edd4764c38bfc1fbe790fa0aedbb655ef8929d82706a245be88be634aca19": "apk108",
              "d49654b957e6c559a6f6996a528b50628b1013bb42dbb513b4956ecbe595a9ec": "apk16"}
APK_NAMES = {"apk108": "Temple Run 1.0.8", "apk16": "Temple Run 1.6.2"}
_hash_cache = {}

def apk_hash(path):
    st = os.stat(path); key = (os.path.abspath(path), st.st_size, st.st_mtime)
    if key not in _hash_cache:
        h = hashlib.sha256()
        with open(path, "rb") as fh:
            for blk in iter(lambda: fh.read(1 << 20), b""): h.update(blk)
        _hash_cache[key] = h.hexdigest()
    return _hash_cache[key]

def identify_apk(path, want):
    """-> (level, message) for the file picked for slot want ("apk108" / "apk16"). level: ok, warn, bad."""
    if not path: return "bad", "No file chosen yet."
    if not os.path.isfile(path): return "bad", "File not found." if not os.path.isdir(path) else "That is a folder; pick the .apk file."
    ext = os.path.splitext(path)[1].lower()
    if ext in (".xapk", ".apkm", ".apks", ".zip"):
        return "bad", f"This is a {ext} bundle. You need the single .apk file of that version."
    try: kind = KNOWN_APKS.get(apk_hash(path))
    except OSError as e: return "bad", f"Can't read the file: {e.strerror or e}"
    if kind == want: return "ok", f"{APK_NAMES[want]}: the exact file this build was verified with."
    if kind: return "bad", f"This is the {APK_NAMES[kind]} APK; it goes in the other box."
    try:
        with zipfile.ZipFile(path) as z: unity = any(n.startswith("assets/bin/Data/") for n in z.namelist())
    except (zipfile.BadZipFile, OSError):
        return "bad", "Not an APK file (or it is damaged / incomplete). Download it again."
    if not unity: return "bad", "This APK has no Unity game data: it is not Temple Run (or it is a split/installer APK)."
    return "warn", (f"Not the tested {APK_NAMES[want]} file (different SHA-256). It may still work, but the build can fail "
                    "or differ. Use the exact version listed above if you can.")

def find_apks(dirs=None, limit_mb=(15, 60)):
    """Look for the two APKs in the usual places. -> {"apk108": path, "apk16": path} for the ones found."""
    home = os.path.expanduser("~")
    dirs = dirs or [os.path.join(home, d) for d in ("Downloads", "Desktop", "Documents")] + [home]
    found, seen = {}, set()
    for d in dirs:
        for pat in ("*.apk", os.path.join("*", "*.apk"), os.path.join("*", "*", "*.apk")):
            for f in glob.glob(os.path.join(d, pat)):
                try: size = os.path.getsize(f)
                except OSError: continue
                if f in seen or not limit_mb[0] << 20 <= size <= limit_mb[1] << 20: continue
                seen.add(f)
                try: kind = KNOWN_APKS.get(apk_hash(f))
                except OSError: continue
                if kind and kind not in found: found[kind] = f
            if len(found) == 2: return found
    return found


def sync_folder(src, dst, log=lambda t: None, stop=lambda: False):
    """Copy a built game folder to dst (the output folder or the Memory Stick). Never wipes dst: it may hold run.sav (a
    paused run) or other files of the player's. Files a previous kit copy wrote (its manifest) and this build no longer
    has are removed. EBOOT.PBP goes last, so an interrupted copy never leaves a new EBOOT with old data. -> file count"""
    man = os.path.join(dst, ".kit_manifest.txt")
    new = sorted(os.path.relpath(os.path.join(d, f), src).replace("\\", "/") for d, _, fs in os.walk(src) for f in fs
                 if f != ".kit_manifest.txt")
    old = open(man, encoding="utf-8").read().splitlines() if os.path.exists(man) else []
    for rel in old:
        if rel and rel not in new and os.path.isfile(os.path.join(dst, rel)): os.remove(os.path.join(dst, rel))
    need = sum(os.path.getsize(os.path.join(src, r)) for r in new)
    os.makedirs(dst, exist_ok=True)
    have = sum(os.path.getsize(os.path.join(dst, r)) for r in new if os.path.isfile(os.path.join(dst, r)))
    free = shutil.disk_usage(dst).free
    if free + have < need: raise BuildError(f"not enough space in {dst}: needs {need / 2**20:.0f} MB, {free / 2**20:.0f} MB free")
    eboot = os.path.join(dst, "EBOOT.PBP")                     # until the copy completes there is no EBOOT: a copy cut short
    if os.path.isfile(eboot): os.remove(eboot)                 # leaves no game to start, never an old one on mixed data
    for rel in sorted(new, key=lambda r: r == "EBOOT.PBP"):
        if stop(): raise BuildError("stopped")
        a, b = os.path.join(src, rel), os.path.join(dst, rel)
        os.makedirs(os.path.dirname(b), exist_ok=True)
        shutil.copy2(a, b)
        if os.path.getsize(a) != os.path.getsize(b): raise BuildError(f"{b} was not written completely (card full or removed?)")
    with open(man, "w", encoding="utf-8") as mf:
        for rel in new: print(rel, file=mf)
    return len(new)


class Builder:
    """Each step is a method; run() calls them in order. log(text) and step(index, state) are UI callbacks."""

    def __init__(self, cfg, log=print, step=lambda i, s, note="": None, stop=lambda: False):
        cfg = dict(cfg)
        if not cfg.get("assetripper"):                           # the bundled copy (tools/AssetRipper, see kit/fetch_tools.py)
            import fetch_tools; cfg["assetripper"] = fetch_tools.find(os.path.join(ROOT, "tools", "AssetRipper"))
        self.c = cfg; self._log = log; self.on_step = step; self.user_stop = stop
        self.procs = set(); self.lock = threading.Lock(); self.abort = False
        self.work = os.path.abspath(cfg["work"]); self.out = os.path.abspath(cfg["out"])
        self.stage = os.path.join(self.work, "stage")                # becomes PSP/GAME/<folder>
        self.steps = [
            ("Check tools and inputs", self.s_check),
            ("Unpack APKs", self.s_unpack),
            ("Extract with AssetRipper", self.s_assetripper),
            ("World meshes and textures", self.s_world),
            ("Menus, HUD and effects", self.s_ui),
            ("Title screen", self.s_title),
            ("Game data (deaths, objectives, path)", self.s_data),
            ("Characters and monster", self.s_chars),
            ("Sound and music", self.s_sound),
            ("Verify against the recorded build", self.s_verify),
            ("Pack (lossless zlib)", self.s_pack),
            ("Icons", self.s_icons),
            ("EBOOT", self.s_eboot),
            ("Assemble output", self.s_output),
        ]
        self.verify_note = ""; self.untested = []
        # What each step needs first. Steps whose needs are met run at the same time (mostly separate processes): the
        # characters only read the unpacked APKs, so they convert while AssetRipper extracts.
        n = {fn.__name__: i for i, (_, fn) in enumerate(self.steps)}
        after = {"s_unpack": ["s_check"], "s_assetripper": ["s_unpack"], "s_chars": ["s_unpack"],
                 "s_world": ["s_assetripper"], "s_ui": ["s_assetripper"], "s_title": ["s_assetripper"],
                 "s_data": ["s_assetripper"], "s_sound": ["s_assetripper"],
                 "s_verify": ["s_world", "s_ui", "s_title", "s_data", "s_chars", "s_sound"], "s_pack": ["s_verify"],
                 "s_icons": ["s_pack"], "s_eboot": ["s_icons"], "s_output": ["s_eboot"]}
        self.deps = {i: {n[d] for d in after.get(fn.__name__, [])} for i, (_, fn) in enumerate(self.steps)}

    def log(self, t):
        with self.lock: self._log(t)

    def stop(self): return self.abort or self.user_stop()

    # ------------------------------------------------------------------ helpers
    def p(self, *a): return os.path.join(self.work, *a)

    def cancel(self):                                            # stop / window closed / a parallel step failed
        self.abort = True
        with self.lock: procs = list(self.procs)
        for pr in procs:
            if pr.poll() is None:
                try: pr.kill()
                except OSError: pass

    def _track(self, pr, on):
        with self.lock: (self.procs.add if on else self.procs.discard)(pr)

    @staticmethod
    def _finished(d):                                            # an unpack / export counts only once its marker is written
        return os.path.isfile(os.path.join(d, DONE))

    def run_py(self, script, *args, env=None):
        exe = [sys.executable, "--run-script"] if FROZEN else [sys.executable, "-u"]     # the app re-runs itself as the script
        cmd = exe + [os.path.join(PIPE, script)] + [str(a) for a in args]
        self.log("$ " + script + " " + " ".join(os.path.basename(str(a)) if os.sep in str(a) or "/" in str(a) else str(a) for a in args))
        e = dict(os.environ); e.update(env or {}); e["PYTHONIOENCODING"] = "utf-8"
        pr = subprocess.Popen(cmd, cwd=PIPE, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, env=e, text=True,
                              encoding="utf-8", errors="replace", creationflags=NOWIN)
        self._track(pr, True); tail = []
        try:
            for line in pr.stdout:
                line = line.rstrip(); tail = (tail + [line])[-30:]
                if line: self.log("    " + line[:200])
                if self.stop(): pr.kill(); raise BuildError("stopped")
            if pr.wait() != 0:
                if self.stop(): raise BuildError("stopped")
                raise BuildError(f"{script} failed:\n" + "\n".join(tail[-8:]))
        finally:
            self._track(pr, False)

    def find_one(self, root, pattern):
        hits = glob.glob(os.path.join(root, "**", pattern), recursive=True)
        if not hits: raise BuildError(f"{pattern} not found under {root}")
        return hits[0]

    def _one(self, i):
        name, fn = self.steps[i]
        if self.stop(): raise BuildError("stopped")
        self.on_step(i, "run"); self.log(f"\n== {name}"); t = time.time()
        try:
            note = fn() or ""
        except BuildError:
            self.on_step(i, "stop" if self.stop() else "fail"); raise
        except Exception as e:
            self.on_step(i, "stop" if self.stop() else "fail")
            if self.stop(): raise BuildError("stopped")
            raise BuildError(f"{name}: {type(e).__name__}: {e}")
        self.on_step(i, "done", note or f"{time.time() - t:.0f}s")

    def run(self):
        os.makedirs(self.work, exist_ok=True)
        try:
            done, running, err = set(), {}, None
            with concurrent.futures.ThreadPoolExecutor(max_workers=len(self.steps)) as ex:
                while len(done) < len(self.steps):
                    if err is None:
                        for i in range(len(self.steps)):
                            if i not in done and i not in running.values() and self.deps[i] <= done:
                                running[ex.submit(self._one, i)] = i
                    if not running: break
                    fin, _ = concurrent.futures.wait(running, return_when=concurrent.futures.FIRST_COMPLETED)
                    for f in fin:
                        i = running.pop(f)
                        if f.exception() is None: done.add(i)
                        elif err is None: err = f.exception(); self.cancel()   # one failed: end the others now
            if err: raise err if isinstance(err, BuildError) else BuildError(str(err))
        except BuildError as e:
            if self.user_stop(): raise BuildError("stopped") from e
            if self.untested and str(e) != "stopped":           # the usual cause: a different APK than the tested one
                raise BuildError(f"{e}\n\nLikely cause: the {' and '.join(self.untested)} APK is not the tested file. "
                                 "Use the exact version listed in the app.") from e
            raise
        return self.verify_note

    # ------------------------------------------------------------------ steps
    def s_check(self):
        for k in ("apk108", "apk16"):
            level, msg = identify_apk(self.c.get(k), k)
            what = f"{APK_NAMES[k]} APK ({os.path.basename(self.c.get(k) or '') or 'not set'})"
            if level == "bad": raise BuildError(f"{what}: {msg}")
            if level == "warn": self.untested.append(APK_NAMES[k])
            self.log(f"    {os.path.basename(self.c[k])}: " + ("WARNING: " if level == "warn" else "") + msg)
        if not self.c.get("assetripper") or not os.path.isfile(self.c["assetripper"]):
            raise BuildError("AssetRipper is missing from tools/AssetRipper (run: python kit/fetch_tools.py)")
        if sys.platform == "darwin":                              # unsigned download inside the app: clear quarantine, keep it executable
            d = os.path.dirname(self.c["assetripper"])
            subprocess.run(["xattr", "-dr", "com.apple.quarantine", d], capture_output=True)
            try: os.chmod(self.c["assetripper"], 0o755)
            except OSError: pass                                  # read-only bundle: the copy below gets the mode
        ar_dir = os.path.dirname(self.c["assetripper"])
        try:                                                      # AssetRipper makes a temp/ folder next to itself
            probe = os.path.join(ar_dir, ".write_test"); open(probe, "w").close(); os.remove(probe)
        except OSError:                                           # read-only app folder: run a copy from the home folder
            copy = os.path.join(HOME, "tools", "AssetRipper")
            exe = os.path.join(copy, os.path.basename(self.c["assetripper"]))
            if not os.path.isfile(exe) or os.path.getsize(exe) != os.path.getsize(self.c["assetripper"]):
                self.log("    the app folder is read-only: copying AssetRipper to " + copy)
                shutil.rmtree(copy, ignore_errors=True); shutil.copytree(ar_dir, copy)
            if not IS_WIN: os.chmod(exe, 0o755)
            self.c["assetripper"] = exe
        missing = []
        for mod in ("UnityPy", "numpy", "PIL", "pygltflib"):
            try: __import__(mod)
            except ImportError: missing.append(mod)
        if missing: raise BuildError("missing Python packages: " + ", ".join(missing) + "  (pip install UnityPy numpy pillow pygltflib)")
        for f in ("DATA.PSP", "PARAM.SFO"):
            if not os.path.isfile(os.path.join(ROOT, "prebuilt", f)): raise BuildError(f"prebuilt/{f} missing (the app ships it)")
        os.makedirs(self.work, exist_ok=True)
        need = 0.3 if self._finished(self.p("ar16")) and not self.c.get("clean") else 1.2   # GB: a first build uses ~0.7
        free = shutil.disk_usage(self.work).free / 2**30
        if free < need: raise BuildError(f"only {free:.1f} GB free on the drive of {self.work}; the build needs about {need:.1f} GB")
        self.log("    inputs OK")

    def s_unpack(self):
        for k, d in (("apk108", "apk108"), ("apk16", "apk16")):
            dst = self.p(d)
            if self._finished(dst) and not self.c.get("clean"):
                self.log(f"    {d}: already unpacked"); continue
            shutil.rmtree(dst, ignore_errors=True)
            with zipfile.ZipFile(self.c[k]) as z: z.extractall(dst)
            open(os.path.join(dst, DONE), "w").close()
            self.log(f"    {d}: unpacked")

    def _ripper(self, apk, exports):
        with socket.socket() as sk:                                # a free port: never talk to some other program on a fixed one
            sk.bind(("127.0.0.1", 0)); port = sk.getsockname()[1]
        # Each copy gets its own folder in work/ for its temp files and log: two started in the same second would otherwise
        # share one log name (the second dies), and the app's own folder may be read-only (Program Files, a macOS bundle).
        run_dir = self.p("assetripper", os.path.splitext(os.path.basename(exports[0][1]))[0])
        shutil.rmtree(run_dir, ignore_errors=True); os.makedirs(run_dir, exist_ok=True)
        pr = subprocess.Popen([self.c["assetripper"], "--headless", "--port", str(port),
                               "--log-path", os.path.join(run_dir, "AssetRipper.log")], stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL, cwd=run_dir, creationflags=NOWIN)
        self._track(pr, True)
        try:
            for _ in range(120):
                if pr.poll() is not None: raise BuildError("AssetRipper exited at start-up")
                if self.stop(): raise BuildError("stopped")
                try: socket.create_connection(("127.0.0.1", port), 1).close(); break
                except OSError: time.sleep(0.5)
            else: raise BuildError("AssetRipper did not start")
            def post(ep, path):                                  # the request runs in a thread, so Stop works mid-export
                box = {}
                def req():
                    try: box["r"] = urllib.request.urlopen(urllib.request.Request(f"http://127.0.0.1:{port}/{ep}",
                            data=urllib.parse.urlencode({"path": path}).encode(), method="POST"), timeout=3600).read()
                    except Exception as e: box["e"] = e
                t = threading.Thread(target=req, daemon=True); t.start()
                while t.is_alive():
                    t.join(0.5)
                    if self.stop(): raise BuildError("stopped")
                    if pr.poll() is not None and t.is_alive(): raise BuildError(f"AssetRipper quit during {ep}")
                if "e" in box: raise BuildError(f"AssetRipper {ep} failed: {box['e']}")
            self.log("    loading " + os.path.basename(apk)); post("LoadFile", apk)
            for kind, out in exports:
                self.log(f"    exporting {kind}"); shutil.rmtree(out, ignore_errors=True); os.makedirs(out, exist_ok=True); post("Export/" + kind, out)
                open(os.path.join(out, DONE), "w").close()
        finally:
            pr.kill(); self._track(pr, False)

    def s_assetripper(self):
        jobs = [(self.c["apk108"], [("UnityProject", self.p("ar108")), ("PrimaryContent", self.p("ar108p"))],
                 self.p("ar108", "ExportedProject", "Assets", "Resources", "ImageData.txt")),
                (self.c["apk16"], [("UnityProject", self.p("ar16"))], None)]
        todo = []
        for apk, exports, probe in jobs:
            done = all(self._finished(o) for _, o in exports) and (probe is None or os.path.exists(probe))
            if done and not self.c.get("clean"): self.log("    " + os.path.basename(apk) + ": already extracted"); continue
            todo.append((apk, exports))
        with concurrent.futures.ThreadPoolExecutor(max_workers=2) as ex:    # one AssetRipper per APK, side by side
            futs = [ex.submit(self._ripper, apk, exports) for apk, exports in todo]
            for f in concurrent.futures.as_completed(futs):
                if f.exception(): self.cancel(); raise f.exception()
        self.find_one(self.p("ar16"), "RecordManager.cs")

    def s_world(self):
        import tex2psp, mesh2psp
        from PIL import Image
        prim = self.p("ar108p"); assets = self.p("assets")
        env = {"TR_PROJECT_ASSETS": self.p("ar108", "ExportedProject", "Assets")}
        content = json.load(open(os.path.join(RECIPE, "content.json")))
        recipe = json.load(open(os.path.join(RECIPE, "textures.json")))
        tex_out = os.path.join(self.stage, "tex"); shutil.rmtree(tex_out, ignore_errors=True); os.makedirs(tex_out)

        def textures():                                          # straight from the export: runs beside the mesh scripts
            pngs = {os.path.splitext(os.path.basename(p))[0]: p for p in glob.glob(os.path.join(prim, "**", "*.png"), recursive=True)}
            want = {n for n, r in recipe.items() if r.get("glb")}; emb = {}
            for g in sorted(glob.glob(os.path.join(prim, "**", "*.glb"), recursive=True)):   # first .glb holding each one
                if want <= emb.keys(): break
                for t, b in mesh2psp.embedded_images(g).items(): emb.setdefault(t, b)
            for name, r in recipe.items():
                if r.get("split") or self.stop(): continue
                src = io.BytesIO(emb[name]) if r.get("glb") else pngs[name]
                tex2psp.convert(Image.open(src).convert("RGBA"), os.path.join(tex_out, name + ".ptex"), r["max"], mips=r["mips"],
                                clamp=r["clamp"], legacy=r["legacy"])
        with concurrent.futures.ThreadPoolExecutor(1) as ex:
            tex_job = ex.submit(textures)
            shutil.rmtree(assets, ignore_errors=True); os.makedirs(assets)
            names = os.path.join(assets, "meshes.txt")                # only the meshes the game uses, no textures
            with open(names, "w") as fh: fh.write("\n".join(content["meshes"]))
            self.run_py("convert_all.py", prim, assets, "--max", "128", "--meshes", names, "--no-tex", env=env)
            self.run_py("lightmap_uv.py", prim, assets, env=env)
            self.run_py("atlas_split.py", prim, assets, env=env)
            sel = self.p("mesh_sel"); shutil.rmtree(sel, ignore_errors=True); os.makedirs(sel)
            for m in content["meshes"]: shutil.copy(os.path.join(assets, "mesh", m + ".pmsh"), sel)
            self.run_py("make_water.py", os.path.join(sel, "water.pmsh"))
            mesh_out = os.path.join(self.stage, "mesh"); shutil.rmtree(mesh_out, ignore_errors=True); os.makedirs(mesh_out)
            self.run_py("subdiv_pmsh.py", sel, mesh_out)
            tex_job.result()
        for name, r in recipe.items():
            if r.get("split"): shutil.copy(os.path.join(assets, "tex", name + ".ptex"), os.path.join(tex_out, name + ".ptex"))
        self.log(f"    {len(os.listdir(mesh_out))} meshes, {len(os.listdir(tex_out))} textures")

    def s_ui(self):
        res = self.p("ar108", "ExportedProject", "Assets", "Resources"); w = self.p("ui"); os.makedirs(w, exist_ok=True)
        self.run_py("ui2psp.py", self.p("apk108", "assets", "bin", "Data"), w)
        self.run_py("hud2psp.py", res, w)
        self.run_py("fx2psp.py", res, w)
        self.run_py("fx2psp.py", res, w, "pk")
        self.run_py("store2psp.py", res, w)
        o = os.path.join(self.stage, "ui"); os.makedirs(o, exist_ok=True)
        for f in UI_FILES: shutil.copy(os.path.join(w, f), o)

    def s_title(self):
        self.run_py("title2psp.py", self.find_one(self.p("ar108p"), "MainMenu2x.png"), self.p("title"))
        o = os.path.join(self.stage, "title"); os.makedirs(o, exist_ok=True)
        shutil.copy(self.p("title", "title.ptex"), o)

    def s_data(self):
        exp = self.p("ar108", "ExportedProject", "Assets")
        da = self.p("deathsrc"); os.makedirs(da, exist_ok=True)
        for f in ("ImageData.txt", "Strings.txt"): shutil.copy(os.path.join(exp, "Resources", f), da)
        self.run_py("tables2bin.py", da, self.find_one(exp, "RecordManager.cs"), self.find_one(self.p("ar16"), "RecordManager.cs"),
                    os.path.join(exp, "Resources", "prefabs", "temple", "walls"), os.path.join(self.stage, "data", "tables.bin"))

    def s_chars(self):
        d108 = self.p("apk108", "assets", "bin", "Data")
        for sub in ("chars", "skin", "monster"): shutil.rmtree(os.path.join(self.stage, sub), ignore_errors=True)
        d16, chars = self.p("apk16", "assets", "bin", "Data"), os.path.join(self.stage, "chars")
        jobs = [("chars2psp.py", d16, chars, c) for c in ("guy", "girl", "bigb", "china", "indi", "conq", "football")]
        jobs += [("skin2psp.py", d108, "9", os.path.join(self.stage, "skin"), "--legacy-tex"),
                 ("skin2psp.py", d108, "14", os.path.join(self.stage, "monster"), "--legacy-tex")]
        workers = max(2, min(len(jobs), (os.cpu_count() or 4) // 2))   # one process each; leave room for the other steps
        with concurrent.futures.ThreadPoolExecutor(workers) as ex:
            for f in [ex.submit(self.run_py, *j) for j in jobs]: f.result()

    def s_sound(self):
        from snd_native import rebuild
        c = json.load(open(os.path.join(RECIPE, "content.json"))); res = self.p("ar108p", "Assets", "Resources")
        o = os.path.join(self.stage, "snd"); shutil.rmtree(o, ignore_errors=True); os.makedirs(o)
        for n in c["sounds"]: rebuild(self.find_one(res, n + ".wav"), os.path.join(o, n + ".psnd"))
        for dst, src in c["music"].items(): shutil.copy(self.find_one(res, src), os.path.join(o, dst))
        self.log(f"    {len(c['sounds'])} sounds, {len(c['music'])} music tracks")

    def s_verify(self):
        exp = json.load(open(os.path.join(RECIPE, "expected.json")))
        same, diff, missing = 0, [], []
        for rel, h in exp.items():
            f = os.path.join(self.stage, rel)
            if not os.path.exists(f): missing.append(rel); continue
            if hashlib.sha256(open(f, "rb").read()).hexdigest() == h["raw"]: same += 1
            else: diff.append(rel)
        extra = [os.path.relpath(os.path.join(d, f), self.stage).replace("\\", "/") for d, _, fs in os.walk(self.stage) for f in fs]
        extra = [e for e in extra if e not in exp]
        for e in extra: os.remove(os.path.join(self.stage, e))        # stray converter outputs the game never loads
        self.log(f"    {same}/{len(exp)} files byte-identical to the recorded build")
        for r in diff[:20]: self.log("    differs: " + r)
        for r in missing[:20]: self.log("    missing: " + r)
        if extra: self.log(f"    removed {len(extra)} extra files not in the recorded build")
        self.verify_note = f"{same}/{len(exp)} identical"
        if missing: raise BuildError(f"{len(missing)} files missing from the build")
        return self.verify_note

    def s_pack(self):
        self.run_py("zpack.py", self.stage)

    def s_icons(self):
        import tex2psp
        from PIL import Image, ImageDraw, ImageFilter, ImageEnhance
        title = tex2psp.decode(self.p("title", "title.ptex")).convert("RGBA")
        logo = title.crop((0, 0, 256, 136)); logo = logo.crop(logo.getbbox())
        idol = None
        with zipfile.ZipFile(self.c["apk16"]) as z:              # the 1.6.x launcher icon (192 px)
            names = [n for n in z.namelist() if n.startswith("res/drawable") and n.endswith("app_icon.png")]
            best = max(names, key=lambda n: Image.open(io.BytesIO(z.read(n))).size[0]) if names else None
            if best: idol = Image.open(io.BytesIO(z.read(best))).convert("RGBA")
        if idol is None:                                         # fall back to the 1.0.8 launcher icon (72 px)
            with zipfile.ZipFile(self.c["apk108"]) as z:
                names = [n for n in z.namelist() if n.startswith("res/drawable") and n.endswith(".png") and "icon" in n]
                if names: idol = Image.open(io.BytesIO(z.read(max(names, key=lambda n: z.getinfo(n).file_size)))).convert("RGBA")
        icon = Image.new("RGBA", (144, 80), (0, 0, 0, 0))
        if idol is not None:                                     # same layout as pipeline/make_icons.py
            f = idol.resize((76, 76), Image.LANCZOS)
            sh = Image.new("RGBA", (80, 80), (0, 0, 0, 0)); sh.paste((0, 0, 0, 150), (2, 2, 78, 78), f.getchannel("A")); sh = sh.filter(ImageFilter.GaussianBlur(2))
            icon.alpha_composite(sh, (0, 1)); icon.alpha_composite(f, (2, 2))
        lw = 66; lg = logo.resize((lw, round(logo.size[1] * lw / logo.size[0])), Image.LANCZOS)
        gl = Image.new("RGBA", (lg.size[0] + 6, lg.size[1] + 6)); gl.paste((0, 0, 0, 200), (3, 3), lg.getchannel("A")); gl = gl.filter(ImageFilter.GaussianBlur(1.5))
        ly = (80 - lg.size[1]) // 2; icon.alpha_composite(gl, (75, ly - 3)); icon.alpha_composite(lg, (78, ly))
        icon_dir = self.p("icons"); os.makedirs(icon_dir, exist_ok=True)
        icon.save(os.path.join(icon_dir, "ICON0.PNG")); icon.save(os.path.join(self.stage, "ui", "icon0.png"))
        if self.c.get("pic1") and os.path.isfile(self.c["pic1"]):
            pic = Image.open(self.c["pic1"]).convert("RGB")
            s = max(480 / pic.width, 272 / pic.height); pic = pic.resize((round(pic.width * s), round(pic.height * s)), Image.LANCZOS)
            pic = pic.crop(((pic.width - 480) // 2, (pic.height - 272) // 2, (pic.width - 480) // 2 + 480, (pic.height - 272) // 2 + 272))
            if not self.c.get("pic1_ready"): pic = ImageEnhance.Brightness(pic).enhance(0.8)
        else:                                                    # no screenshot given: dark gradient with the logo
            pic = Image.new("RGB", (480, 272)); d = ImageDraw.Draw(pic)
            for y in range(272): d.line((0, y, 479, y), fill=(int(28 - y * 0.06), int(22 - y * 0.05), int(16 - y * 0.04)))
            big = logo.resize((300, round(logo.size[1] * 300 / logo.size[0])), Image.LANCZOS)
            pic.paste(big, ((480 - big.width) // 2, (272 - big.height) // 2), big)
        pic.save(os.path.join(icon_dir, "PIC1.PNG"))
        self.log("    ICON0.PNG 144x80, PIC1.PNG 480x272" + ("" if idol is not None else " (no launcher icon found)"))

    def s_eboot(self):
        """The game program is the same for every build (prebuilt/, compiled from psp/ by CI); only the icons come from the
        APKs, so the EBOOT is packed here, as pack-pbp would."""
        import pbp
        rd = lambda *a: open(os.path.join(*a), "rb").read()
        e = pbp.pack(rd(ROOT, "prebuilt", "PARAM.SFO"), rd(ROOT, "prebuilt", "DATA.PSP"), rd(self.p("icons", "ICON0.PNG")), rd(self.p("icons", "PIC1.PNG")))
        open(os.path.join(self.stage, "EBOOT.PBP"), "wb").write(e)
        self.log(f"    EBOOT.PBP {len(e) // 1024} KB")

    def s_output(self):
        dst = os.path.join(self.out, "PSP", "GAME", self.c.get("folder", "TEMPLERUN"))
        sync_folder(self.stage, dst, self.log, self.stop)
        n = sum(len(fs) for _, _, fs in os.walk(dst)); size = sum(os.path.getsize(os.path.join(d, f)) for d, _, fs in os.walk(dst) for f in fs)
        self.output_dir = dst
        self.log(f"    {dst}\n    {n} files, {size / 1048576:.1f} MB" + ("" if os.path.exists(os.path.join(dst, "EBOOT.PBP")) else "  (no EBOOT: add one)"))
        return f"{size / 1048576:.1f} MB"


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--apk108", required=True); ap.add_argument("--apk16", required=True)
    ap.add_argument("--assetripper", help="default: the bundled tools/AssetRipper"); ap.add_argument("--pic1")
    ap.add_argument("--out", default=os.path.join(HOME, "out")); ap.add_argument("--work", default=os.path.join(HOME, "work"))
    ap.add_argument("--clean", action="store_true")
    a = ap.parse_args()
    cfg = dict(apk108=a.apk108, apk16=a.apk16, assetripper=a.assetripper, pic1=a.pic1, out=a.out, work=a.work,
               clean=a.clean)
    try:
        print("\nDone:", Builder(cfg).run())
    except BuildError as e:
        print("\nFAILED:", e); sys.exit(1)


if __name__ == "__main__":
    main()
