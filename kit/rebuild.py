"""Builds the Temple Run PSP port from your own APKs.

Takes the two APKs, extracts their assets with the bundled AssetRipper, runs every converter in pipeline/ in the order
they were first used, checks each output against recipe/expected.json (hashes of the verified build), packs, and packs
the EBOOT from the prebuilt game program (prebuilt/). The repo holds code and recipes only; every game asset comes from
your APKs at build time.

CLI:  python kit/rebuild.py --apk108 <1.0.8 apk> --apk16 <1.6.x apk>
                            [--out <dir>] [--work <dir>] [--pic1 <png>] [--clean]
The UI (kit/rebuild_gui.pyw) drives the same Builder.
"""
import argparse, glob, hashlib, io, json, os, shutil, socket, subprocess, sys, threading, time, urllib.parse, urllib.request, zipfile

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


class Builder:
    """Each step is a method; run() calls them in order. log(text) and step(index, state) are UI callbacks."""

    def __init__(self, cfg, log=print, step=lambda i, s, note="": None, stop=lambda: False):
        cfg = dict(cfg)
        if not cfg.get("assetripper"):                           # the bundled copy (tools/AssetRipper, see kit/fetch_tools.py)
            import fetch_tools; cfg["assetripper"] = fetch_tools.find(os.path.join(ROOT, "tools", "AssetRipper"))
        self.c = cfg; self.log = log; self.on_step = step; self.stop = stop; self.proc = None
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
        self.verify_note = ""

    # ------------------------------------------------------------------ helpers
    def p(self, *a): return os.path.join(self.work, *a)

    def cancel(self):                                            # window closed: end the running tool too
        pr = self.proc
        if pr and pr.poll() is None:
            try: pr.kill()
            except OSError: pass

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
        self.proc = pr; tail = []
        for line in pr.stdout:
            line = line.rstrip(); tail = (tail + [line])[-30:]
            if line: self.log("    " + line[:200])
            if self.stop(): pr.kill(); raise BuildError("stopped")
        if pr.wait() != 0:
            raise BuildError(f"{script} failed:\n" + "\n".join(tail[-8:]))

    def find_one(self, root, pattern):
        hits = glob.glob(os.path.join(root, "**", pattern), recursive=True)
        if not hits: raise BuildError(f"{pattern} not found under {root}")
        return hits[0]

    def run(self):
        os.makedirs(self.work, exist_ok=True)
        for i, (name, fn) in enumerate(self.steps):
            if self.stop(): raise BuildError("stopped")
            self.on_step(i, "run"); self.log(f"\n== {name}"); t = time.time()
            try:
                note = fn() or ""
            except BuildError:
                self.on_step(i, "fail"); raise
            except Exception as e:
                self.on_step(i, "fail"); raise BuildError(f"{name}: {type(e).__name__}: {e}")
            self.on_step(i, "skip" if note == "skipped" else "done", note or f"{time.time() - t:.0f}s")
        return self.verify_note

    # ------------------------------------------------------------------ steps
    def s_check(self):
        for k, what in (("apk108", "1.0.8 APK"), ("apk16", "1.6.x APK")):
            if not self.c.get(k) or not os.path.isfile(self.c[k]): raise BuildError(f"{what} not set or missing: {self.c.get(k)}")
        known = {"299edd4764c38bfc1fbe790fa0aedbb655ef8929d82706a245be88be634aca19": "1.0.8 (11)",
                 "d49654b957e6c559a6f6996a528b50628b1013bb42dbb513b4956ecbe595a9ec": "1.6.2 (13)"}
        for k, want in (("apk108", "1.0.8 (11)"), ("apk16", "1.6.2 (13)")):
            h = hashlib.sha256()
            with open(self.c[k], "rb") as fh:
                for blk in iter(lambda: fh.read(1 << 20), b""): h.update(blk)
            got = known.get(h.hexdigest())
            if got == want: self.log(f"    {os.path.basename(self.c[k])}: the tested {want} file")
            elif got: raise BuildError(f"{os.path.basename(self.c[k])} is the {got} APK; this field needs {want}")
            else: self.log(f"    WARNING: {os.path.basename(self.c[k])} is not the tested {want} file (SHA-256 differs); "
                           "the build may fail or not match the reference")
        if not self.c.get("assetripper") or not os.path.isfile(self.c["assetripper"]):
            raise BuildError("AssetRipper is missing from tools/AssetRipper (run: python kit/fetch_tools.py)")
        if sys.platform == "darwin":                              # unsigned download inside the app: clear quarantine, keep it executable
            d = os.path.dirname(self.c["assetripper"])
            subprocess.run(["xattr", "-dr", "com.apple.quarantine", d], capture_output=True)
            os.chmod(self.c["assetripper"], 0o755)
        missing = []
        for mod in ("UnityPy", "numpy", "PIL", "pygltflib"):
            try: __import__(mod)
            except ImportError: missing.append(mod)
        if missing: raise BuildError("missing Python packages: " + ", ".join(missing) + "  (pip install UnityPy numpy pillow pygltflib)")
        for k in ("apk108", "apk16"):
            with zipfile.ZipFile(self.c[k]) as z:
                if not any(n.startswith("assets/bin/Data/") for n in z.namelist()): raise BuildError(f"{self.c[k]} has no Unity data")
        for f in ("DATA.PSP", "PARAM.SFO"):
            if not os.path.isfile(os.path.join(ROOT, "prebuilt", f)): raise BuildError(f"prebuilt/{f} missing (the app ships it)")
        os.makedirs(self.work, exist_ok=True)
        need = 1.0 if self._finished(self.p("ar16")) and not self.c.get("clean") else 4.0   # GB: a first build extracts ~3 GB
        free = shutil.disk_usage(self.work).free / 2**30
        if free < need: raise BuildError(f"only {free:.1f} GB free on the drive of {self.work}; the build needs about {need:.0f} GB")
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
        pr = subprocess.Popen([self.c["assetripper"], "--headless", "--port", str(port)], stdout=subprocess.DEVNULL,
                              stderr=subprocess.DEVNULL, cwd=os.path.dirname(self.c["assetripper"]),
                              creationflags=NOWIN)
        self.proc = pr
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
            pr.kill(); self.proc = None

    def s_assetripper(self):
        jobs = [(self.c["apk108"], [("UnityProject", self.p("ar108")), ("PrimaryContent", self.p("ar108p"))],
                 self.p("ar108", "ExportedProject", "Assets", "Resources", "ImageData.txt")),
                (self.c["apk16"], [("UnityProject", self.p("ar16"))], None)]
        for apk, exports, probe in jobs:
            done = all(self._finished(o) for _, o in exports) and (probe is None or os.path.exists(probe))
            if done and not self.c.get("clean"): self.log("    " + os.path.basename(apk) + ": already extracted"); continue
            self._ripper(apk, exports)
        self.find_one(self.p("ar16"), "RecordManager.cs")

    def s_world(self):
        import tex2psp, mesh2psp
        from PIL import Image
        prim = self.p("ar108p"); assets = self.p("assets")
        env = {"TR_PROJECT_ASSETS": self.p("ar108", "ExportedProject", "Assets")}
        shutil.rmtree(assets, ignore_errors=True)
        self.run_py("convert_all.py", prim, assets, "--max", "128", env=env)
        for name, png, mx in (("Temple_Run_Material", "wallTexture.png", 512), ("Temple_Run_Trees_Material", "treeTexture.png", 512),
                              ("terrainTexture", "terrainTexture.png", 256)):     # atlas name -> its source image (as in atlas_split.ATLAS)
            tex2psp.convert(self.find_one(prim, png), os.path.join(assets, "tex", name + ".ptex"), mx, mips=True)
        self.run_py("lightmap_uv.py", prim, assets, env=env)
        self.run_py("atlas_split.py", prim, assets, env=env)
        content = json.load(open(os.path.join(RECIPE, "content.json")))
        sel = self.p("mesh_sel"); shutil.rmtree(sel, ignore_errors=True); os.makedirs(sel)
        for m in content["meshes"]: shutil.copy(os.path.join(assets, "mesh", m + ".pmsh"), sel)
        self.run_py("make_water.py", os.path.join(sel, "water.pmsh"))
        mesh_out = os.path.join(self.stage, "mesh"); shutil.rmtree(mesh_out, ignore_errors=True); os.makedirs(mesh_out)
        self.run_py("subdiv_pmsh.py", sel, mesh_out)
        pngs = {os.path.splitext(os.path.basename(p))[0]: p for p in glob.glob(os.path.join(prim, "**", "*.png"), recursive=True)}
        emb = {}
        for g in sorted(glob.glob(os.path.join(prim, "**", "*.glb"), recursive=True)):
            for t, b in mesh2psp.embedded_images(g).items(): emb.setdefault(t, b)
        tex_out = os.path.join(self.stage, "tex"); shutil.rmtree(tex_out, ignore_errors=True); os.makedirs(tex_out)
        for name, r in json.load(open(os.path.join(RECIPE, "textures.json"))).items():
            dst = os.path.join(tex_out, name + ".ptex")
            if r.get("split"): shutil.copy(os.path.join(assets, "tex", name + ".ptex"), dst); continue
            src = io.BytesIO(emb[name]) if r.get("glb") else pngs[name]
            tex2psp.convert(Image.open(src).convert("RGBA"), dst, r["max"], mips=r["mips"], clamp=r["clamp"], legacy=r["legacy"])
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
        self.run_py("chars2psp.py", self.p("apk16", "assets", "bin", "Data"), os.path.join(self.stage, "chars"))
        self.run_py("skin2psp.py", d108, "9", os.path.join(self.stage, "skin"), "--legacy-tex")
        self.run_py("skin2psp.py", d108, "14", os.path.join(self.stage, "monster"), "--legacy-tex")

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
        # Never wipe the folder: it may be on the Memory Stick, holding run.sav (a paused run) or other files of the player's.
        # Files are copied over; only files a previous kit build wrote (its manifest) and this build no longer has are removed.
        man = os.path.join(dst, ".kit_manifest.txt")
        new = sorted(os.path.relpath(os.path.join(d, f), self.stage).replace("\\", "/") for d, _, fs in os.walk(self.stage) for f in fs)
        old = open(man, encoding="utf-8").read().splitlines() if os.path.exists(man) else []
        for rel in old:
            if rel and rel not in new and os.path.isfile(os.path.join(dst, rel)): os.remove(os.path.join(dst, rel))
        for rel in new:
            os.makedirs(os.path.dirname(os.path.join(dst, rel)), exist_ok=True)
            shutil.copy2(os.path.join(self.stage, rel), os.path.join(dst, rel))
        with open(man, "w", encoding="utf-8") as mf:
            for rel in new: print(rel, file=mf)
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
