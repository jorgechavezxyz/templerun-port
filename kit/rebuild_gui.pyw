"""Desktop app for kit/rebuild.py: pick the two APKs, press Build, copy the result to the Memory Stick. Settings are kept
in kit_settings.json in the app's home folder (kit/settings.json when run from source; git-ignored)."""
import glob, json, os, queue, runpy, shutil, string, subprocess, sys, threading, time

if len(sys.argv) > 2 and sys.argv[1] == "--run-script":      # packaged app: run one pipeline script in this process
    script = sys.argv[2]; sys.argv = sys.argv[2:]; sys.path.insert(0, os.path.dirname(script))
    if sys.stdout is None: sys.stdout = open(1, "w", encoding="utf-8", errors="replace", closefd=False)   # windowed bootloader
    if sys.stderr is None: sys.stderr = sys.stdout
    sys.stdout.reconfigure(line_buffering=True)
    try:
        runpy.run_path(script, run_name="__main__")
    except SystemExit:
        raise
    except BaseException:                                    # print and exit: in the windowed app an uncaught error would
        import traceback; traceback.print_exc(file=sys.stdout)   # open a hidden "Unhandled exception" dialog and hang the build
        sys.stdout.flush(); os._exit(1)
    sys.exit(0)

if sys.platform == "win32":                                  # sharp text on scaled (high-DPI) Windows displays
    try:
        import ctypes; ctypes.windll.shcore.SetProcessDpiAwareness(1)
    except Exception:
        pass

import tkinter as tk
from tkinter import filedialog, messagebox, ttk

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rebuild import Builder, BuildError, ROOT, HOME, IS_WIN, identify_apk, find_apks, sync_folder

os.makedirs(HOME, exist_ok=True)
SETTINGS = os.path.join(HOME, "kit_settings.json") if HOME != ROOT else os.path.join(ROOT, "kit", "settings.json")
MAC = sys.platform == "darwin"
GAME_FOLDER = "TEMPLERUN"

BG, PANEL, FIELD, LINE = "#16181d", "#1e2128", "#262a33", "#323743"
TEXT, DIM, ACCENT, OK, BAD, WARN = "#e6e8ee", "#8a90a0", "#5b8cff", "#3ecf8e", "#ff6b6b", "#f5b041"
UIF = "Segoe UI" if IS_WIN else ("Helvetica Neue" if MAC else "DejaVu Sans")
FONT, MONO = (UIF, 10 if IS_WIN else 12), (("Cascadia Mono", 9) if IS_WIN else ("Menlo", 11) if MAC else ("DejaVu Sans Mono", 9))
SMALL = (UIF, 9 if IS_WIN else 11)

APKS = [   # key, label, which file, what it gives the game
    ("apk108", "Temple Run 1.0.8 APK", "version 1.0.8 (build 11), 24.4 MB",
     "the world, menus, sounds, music and game data"),
    ("apk16", "Temple Run 1.6.2 APK", "version 1.6.2 (build 13), 35.0 MB",
     "the seven characters, the Glitch objective and the XMB icon"),
]
NEEDS = ("1.  The two Temple Run APK files below, as single .apk files (not .xapk or .apkm bundles). They must be these "
         "exact versions: other versions are not supported.",
         "2.  About 1.2 GB of free disk space. A build takes about a minute.",
         "3.  To play: a PSP with custom firmware (for homebrew), or the PPSSPP emulator.")
MARK = {"ok": ("\u2713", OK), "warn": ("!", WARN), "bad": ("\u2715", BAD), "busy": ("\u2026", DIM), "": ("", DIM)}


def memory_sticks():
    """Drives / volumes that look like a PSP Memory Stick (they have a PSP folder)."""
    found = []
    if IS_WIN:
        import ctypes
        mask = ctypes.windll.kernel32.GetLogicalDrives()
        for i, letter in enumerate(string.ascii_uppercase):
            root = f"{letter}:\\"
            # removable drives only: never touch network or optical drives (a disconnected one can hang)
            if mask >> i & 1 and ctypes.windll.kernel32.GetDriveTypeW(root) == 2 and os.path.isdir(os.path.join(root, "PSP")):
                found.append(root)
    elif MAC:
        found = [v for v in glob.glob("/Volumes/*") if os.path.isdir(os.path.join(v, "PSP"))]
    else:
        found = [v for v in glob.glob("/media/*/*") + glob.glob("/run/media/*/*") if os.path.isdir(os.path.join(v, "PSP"))]
    return found


def stick_root(p):
    """The card's root from whatever folder was picked: the root, its PSP, PSP/GAME or PSP/GAME/TEMPLERUN folder."""
    p = os.path.normpath(p)
    parts = [x.upper() for x in p.replace("\\", "/").rstrip("/").split("/")]
    for tail in (["PSP", "GAME", GAME_FOLDER], ["PSP", "GAME"], ["PSP"]):
        if parts[-len(tail):] == tail:
            for _ in tail: p = os.path.dirname(p)
            return p
    return p


class App(tk.Tk):
    def __init__(self):
        super().__init__()
        self.sc = sc = max(1.0, self.winfo_fpixels("1i") / 96)
        self.title("Temple Run Port"); self.configure(bg=BG)
        w, h = int(1120 * sc), int(800 * sc)
        w, h = min(w, self.winfo_screenwidth() - 40), min(h, self.winfo_screenheight() - 80)
        self.geometry(f"{w}x{h}"); self.minsize(min(w, int(980 * sc)), min(h, int(680 * sc)))
        self.cfg = {"out": os.path.join(HOME, "out")}
        try:
            with open(SETTINGS) as fh: self.cfg.update(json.load(fh))
        except Exception:
            pass
        self.q = queue.Queue(); self.worker = None; self.stop_flag = False; self.t0 = 0; self.builder = None
        self.apk_state = {}; self.check_gen = {}; self.done_steps = 0; self.output_dir = None
        self._style(); self._layout(); self.after(60, self._pump)
        self.protocol("WM_DELETE_WINDOW", self._close)
        for k, *_ in APKS: self._check_apk(k)
        if not any(self.vars[k].get() for k, *_ in APKS): self.after(300, lambda: self._find(quiet=True))

    # ------------------------------------------------------------------ look
    def _style(self):
        s = ttk.Style(self); s.theme_use("clam")
        s.configure(".", background=BG, foreground=TEXT, font=FONT, bordercolor=LINE, lightcolor=LINE, darkcolor=LINE)
        s.configure("Panel.TFrame", background=PANEL)
        s.configure("TLabel", background=PANEL, foreground=TEXT)
        s.configure("Bold.TLabel", background=PANEL, foreground=TEXT, font=(UIF, FONT[1], "bold"))
        s.configure("Dim.TLabel", background=PANEL, foreground=DIM, font=SMALL)
        s.configure("Head.TLabel", background=BG, foreground=TEXT, font=(UIF, 17, "bold"))
        s.configure("Sub.TLabel", background=BG, foreground=DIM)
        s.configure("Sec.TLabel", background=PANEL, foreground=ACCENT, font=(UIF, SMALL[1], "bold"))
        s.configure("TEntry", fieldbackground=FIELD, foreground=TEXT, insertcolor=TEXT, bordercolor=LINE, padding=5)
        s.map("TEntry", bordercolor=[("focus", ACCENT)])
        s.configure("TButton", background=FIELD, foreground=TEXT, padding=(10, 5), borderwidth=0)
        s.map("TButton", background=[("active", LINE), ("disabled", PANEL)], foreground=[("disabled", DIM)])
        s.configure("Alt.TButton", background=LINE, foreground=TEXT, padding=(12, 8))
        s.map("Alt.TButton", background=[("active", "#3d4352")])
        s.configure("Accent.TButton", background=ACCENT, foreground="#ffffff", font=(UIF, FONT[1], "bold"), padding=(18, 8))
        s.map("Accent.TButton", background=[("active", "#4a7af0"), ("disabled", LINE)])
        s.configure("TCheckbutton", background=PANEL, foreground=TEXT, indicatorbackground=FIELD, indicatorforeground=ACCENT)
        s.map("TCheckbutton", background=[("active", PANEL)], indicatorbackground=[("selected", FIELD)])
        s.configure("Vertical.TScrollbar", background=FIELD, troughcolor="#111317", bordercolor="#111317", arrowcolor=DIM,
                    lightcolor=FIELD, darkcolor=FIELD)
        s.map("Vertical.TScrollbar", background=[("active", LINE)])
        s.configure("Horizontal.TProgressbar", troughcolor=FIELD, background=ACCENT, bordercolor=FIELD, lightcolor=ACCENT, darkcolor=ACCENT, thickness=6)

    def _note(self, parent, text):
        return ttk.Label(parent, text=text, style="Dim.TLabel", wraplength=int(440 * self.sc), justify="left")

    def _layout(self):
        head = tk.Frame(self, bg=BG); head.pack(fill="x", padx=22, pady=(16, 10))
        ttk.Label(head, text="Temple Run Port", style="Head.TLabel").pack(anchor="w")
        ttk.Label(head, text="Builds Temple Run for the Sony PSP from your own copy of the Android game. "
                             "No game files come with this app: everything is made from the two APKs you give it.",
                  style="Sub.TLabel").pack(anchor="w", pady=(2, 0))
        body = tk.Frame(self, bg=BG); body.pack(fill="both", expand=True, padx=22, pady=(0, 18))
        body.columnconfigure(0, weight=0, minsize=int(480 * self.sc)); body.columnconfigure(1, weight=1); body.rowconfigure(0, weight=1)

        left = ttk.Frame(body, style="Panel.TFrame", padding=16); left.grid(row=0, column=0, sticky="nsew", padx=(0, 14))
        ttk.Label(left, text="WHAT YOU NEED", style="Sec.TLabel").pack(anchor="w")
        for n in NEEDS: self._note(left, n).pack(anchor="w", pady=(3, 0))

        apkhead = ttk.Frame(left, style="Panel.TFrame"); apkhead.pack(fill="x", pady=(16, 2))
        ttk.Label(apkhead, text="STEP 1   CHOOSE THE APK FILES", style="Sec.TLabel").pack(side="left")
        self.find_btn = ttk.Button(apkhead, text="Find them for me", command=self._find); self.find_btn.pack(side="right")
        self.vars, self.marks, self.notes = {}, {}, {}
        for key, label, ver, gives in APKS:
            row = ttk.Frame(left, style="Panel.TFrame"); row.pack(fill="x", pady=(6, 0))
            top = ttk.Frame(row, style="Panel.TFrame"); top.pack(fill="x")
            ttk.Label(top, text=label, style="Bold.TLabel").pack(side="left")
            ttk.Label(top, text=ver, style="Dim.TLabel").pack(side="right")
            line = ttk.Frame(row, style="Panel.TFrame"); line.pack(fill="x", pady=(3, 0))
            v = tk.StringVar(value=self.cfg.get(key) or ""); self.vars[key] = v
            ttk.Entry(line, textvariable=v).pack(side="left", fill="x", expand=True)
            ttk.Button(line, text="Browse...", command=lambda k=key: self._browse_apk(k)).pack(side="left", padx=(6, 0))
            st = ttk.Frame(row, style="Panel.TFrame"); st.pack(fill="x", pady=(2, 0))
            m = tk.Label(st, text="", fg=DIM, bg=PANEL, font=(UIF, FONT[1], "bold"), width=2, anchor="w"); m.pack(side="left", anchor="n")
            n = tk.Label(st, text="", fg=DIM, bg=PANEL, font=SMALL, anchor="w", justify="left", wraplength=int(420 * self.sc))
            n.pack(side="left", fill="x")
            self.marks[key], self.notes[key] = m, n
            v.trace_add("write", lambda *_a, k=key: self.after(400, lambda: self._check_apk(k)))

        ttk.Label(left, text="STEP 2   WHERE TO PUT THE GAME", style="Sec.TLabel").pack(anchor="w", pady=(16, 2))
        line = ttk.Frame(left, style="Panel.TFrame"); line.pack(fill="x", pady=(3, 0))
        self.vars["out"] = tk.StringVar(value=self.cfg.get("out") or os.path.join(HOME, "out"))
        ttk.Entry(line, textvariable=self.vars["out"]).pack(side="left", fill="x", expand=True)
        ttk.Button(line, text="Browse...", command=self._browse_out).pack(side="left", padx=(6, 0))
        self._note(left, f"A folder on this computer. The game is written to PSP/GAME/{GAME_FOLDER} inside it; "
                         "after the build you copy it to the Memory Stick (step 4).").pack(anchor="w", pady=(2, 0))
        line = ttk.Frame(left, style="Panel.TFrame"); line.pack(fill="x", pady=(8, 0))
        ttk.Label(line, text="XMB picture (optional)").pack(side="left")
        self.vars["pic1"] = tk.StringVar(value=self.cfg.get("pic1") or "")
        ttk.Button(line, text="Clear", command=lambda: self.vars["pic1"].set("")).pack(side="right")
        ttk.Button(line, text="Browse...", command=self._browse_pic).pack(side="right", padx=6)
        self.pic_note = tk.Label(left, text="", fg=DIM, bg=PANEL, font=SMALL, anchor="w", justify="left",
                                 wraplength=int(440 * self.sc)); self.pic_note.pack(anchor="w")
        self.vars["pic1"].trace_add("write", lambda *_: self._pic_text()); self._pic_text()
        self.clean = tk.BooleanVar(value=False)
        ttk.Checkbutton(left, text="Start fresh (extract both APKs again; only if a build went wrong)",
                        variable=self.clean).pack(anchor="w", pady=(10, 0))

        acts = ttk.Frame(left, style="Panel.TFrame"); acts.pack(fill="x", side="bottom", pady=(12, 0))
        ttk.Label(acts, text="STEP 3", style="Sec.TLabel").pack(side="left", padx=(0, 10))
        self.build_btn = ttk.Button(acts, text="Build", style="Accent.TButton", command=self._build); self.build_btn.pack(side="left")
        self.stop_btn = ttk.Button(acts, text="Stop", command=self._stop, state="disabled"); self.stop_btn.pack(side="left", padx=8)

        right = ttk.Frame(body, style="Panel.TFrame", padding=16); right.grid(row=0, column=1, sticky="nsew")
        hdr = ttk.Frame(right, style="Panel.TFrame"); hdr.pack(fill="x")
        ttk.Label(hdr, text="PROGRESS", style="Sec.TLabel").pack(side="left")
        self.status = ttk.Label(hdr, text="Ready: choose the APKs, then press Build", style="Dim.TLabel"); self.status.pack(side="right")
        self.bar = ttk.Progressbar(right, mode="determinate", style="Horizontal.TProgressbar"); self.bar.pack(fill="x", pady=(8, 8))
        self.step_box = tk.Frame(right, bg=PANEL); self.step_box.pack(fill="x")
        self.rows = []
        names = [n for n, _ in Builder({"work": HOME, "out": HOME, "assetripper": "-"}).steps]
        for i, name in enumerate(names):
            r = tk.Frame(self.step_box, bg=PANEL); r.grid(row=i % 7, column=i // 7, sticky="we", padx=(0, 16))
            dot = tk.Label(r, text="\u25cb", fg=DIM, bg=PANEL, font=FONT, width=2); dot.pack(side="left")
            lab = tk.Label(r, text=name, fg=DIM, bg=PANEL, font=SMALL, anchor="w"); lab.pack(side="left")
            note = tk.Label(r, text="", fg=DIM, bg=PANEL, font=SMALL); note.pack(side="right")
            self.rows.append((dot, lab, note))
        self.step_box.columnconfigure(0, weight=1); self.step_box.columnconfigure(1, weight=1)

        self.done_box = tk.Frame(right, bg=FIELD, padx=14, pady=10)        # shown after a successful build
        tk.Label(self.done_box, text="STEP 4   PUT IT ON THE PSP", fg=OK, bg=FIELD, font=(UIF, SMALL[1], "bold")).pack(anchor="w")
        self.done_text = tk.Label(self.done_box, text="", fg=TEXT, bg=FIELD, font=SMALL, justify="left", anchor="w",
                                  wraplength=int(520 * self.sc)); self.done_text.pack(anchor="w", pady=(4, 8))
        b = tk.Frame(self.done_box, bg=FIELD); b.pack(anchor="w")
        self.copy_btn = ttk.Button(b, text="Copy to Memory Stick...", style="Accent.TButton", command=self._copy); self.copy_btn.pack(side="left")
        ttk.Button(b, text="Open the game folder", style="Alt.TButton", command=self._open).pack(side="left", padx=8)

        self.details = ttk.Label(right, text="DETAILS", style="Sec.TLabel"); self.details.pack(anchor="w", pady=(12, 4))
        lf = tk.Frame(right, bg=LINE); lf.pack(fill="both", expand=True)
        self.logw = tk.Text(lf, bg="#111317", fg="#c9cdd6", insertbackground=TEXT, font=MONO, relief="flat", wrap="word",
                            padx=10, pady=8, borderwidth=0, highlightthickness=0, height=8)
        sb = ttk.Scrollbar(lf, command=self.logw.yview); self.logw.configure(yscrollcommand=sb.set)
        sb.pack(side="right", fill="y"); self.logw.pack(fill="both", expand=True, padx=1, pady=1)
        self.logw.tag_configure("head", foreground=TEXT, font=(MONO[0], MONO[1], "bold"))
        self.logw.tag_configure("bad", foreground=BAD); self.logw.tag_configure("good", foreground=OK)
        self.logw.tag_configure("warn", foreground=WARN)
        self.logw.configure(state="disabled")

    # ------------------------------------------------------------------ inputs
    def _browse_apk(self, key):
        cur = self.vars[key].get(); start = os.path.dirname(cur) if cur else os.path.join(os.path.expanduser("~"), "Downloads")
        p = filedialog.askopenfilename(title="Choose the " + dict((k, l) for k, l, *_ in APKS)[key], initialdir=start,
                                       filetypes=[("Android app (.apk)", "*.apk"), ("All files", "*.*")])
        if p: self.vars[key].set(os.path.normpath(p))

    def _browse_out(self):
        p = filedialog.askdirectory(title="Where should the game be written?", initialdir=self.vars["out"].get() or HOME)
        if p: self.vars["out"].set(os.path.normpath(p))

    def _browse_pic(self):
        p = filedialog.askopenfilename(title="Picture for the XMB background", initialdir=os.path.expanduser("~"),
                                       filetypes=[("Images", "*.png *.jpg *.jpeg"), ("All files", "*.*")])
        if p: self.vars["pic1"].set(os.path.normpath(p))

    def _pic_text(self):
        p = self.vars["pic1"].get().strip()
        self.pic_note.configure(text=("Shown behind the game in the PSP menu: " + os.path.basename(p)) if p else
                                "Shown behind the game in the PSP menu. Without one, a dark card with the logo is used.",
                                fg=(BAD if p and not os.path.isfile(p) else DIM))

    def _set_mark(self, key, level, msg):
        sym, col = MARK[level]
        self.marks[key].configure(text=sym, fg=col); self.notes[key].configure(text=msg, fg=col if level in ("ok", "bad", "warn") else DIM)
        self.apk_state[key] = level

    def _check_apk(self, key):
        """Identify the chosen file in the background (hashing takes a moment) and show the verdict under the field."""
        path = self.vars[key].get().strip()
        gen = self.check_gen.get(key, 0) + 1; self.check_gen[key] = gen
        if not path:
            gives = dict((k, g) for k, _l, _v, g in APKS)[key]
            self._set_mark(key, "", "Gives the game " + gives + "."); self.apk_state[key] = "empty"; return
        self._set_mark(key, "busy", "Checking the file...")
        def work():
            level, msg = identify_apk(path, key)
            self.q.put(("apk", key, gen, level, msg))
        threading.Thread(target=work, daemon=True).start()

    def _find(self, quiet=False):
        self.find_btn.configure(state="disabled", text="Searching...")
        def work():
            try: found = find_apks()
            except Exception: found = {}
            self.q.put(("found", found, quiet))
        threading.Thread(target=work, daemon=True).start()

    def _found(self, found, quiet):
        self.find_btn.configure(state="normal", text="Find them for me")
        for k, p in found.items():
            if not (quiet and self.vars[k].get()): self.vars[k].set(p)
        missing = [l for k, l, *_ in APKS if k not in found]
        if quiet: return
        if not missing: messagebox.showinfo("Find the APKs", "Found both APK files.")
        else:
            messagebox.showinfo("Find the APKs", ("Found one of them. " if found else "") + "Not found: " + ", ".join(missing) +
                                ".\n\nSearched Downloads, Desktop, Documents and your home folder (two folders deep) for the exact "
                                "files. Use Browse... to pick it yourself.")

    def _collect(self):
        c = {k: (v.get().strip() or None) for k, v in self.vars.items()}
        c["out"] = c["out"] or os.path.join(HOME, "out"); c["clean"] = self.clean.get()
        c["work"] = os.path.join(HOME, "work")
        return c

    # ------------------------------------------------------------------ build
    def _build(self):
        c = self._collect()
        bad = [(l, self.notes[k].cget("text")) for k, l, *_ in APKS if self.apk_state.get(k) not in ("ok", "warn")]
        if bad:
            messagebox.showerror("Can't build yet", "\n\n".join(
                f"{l}: " + ("not chosen yet. Press \"Find them for me\" or Browse..." if self.apk_state.get(k) == "empty" else
                            "still being checked, try again in a moment." if self.apk_state.get(k) == "busy" else m)
                for (l, m), k in zip(bad, [k for k, *_ in APKS if self.apk_state.get(k) not in ("ok", "warn")])))
            return
        warn = [l for k, l, *_ in APKS if self.apk_state.get(k) == "warn"]
        if warn and not messagebox.askyesno("Untested APK", " and ".join(warn) + ": not the exact tested file. "
                                            "The build may fail or come out different.\n\nBuild anyway?"):
            return
        if c.get("pic1") and not os.path.isfile(c["pic1"]):
            messagebox.showerror("Can't build yet", "The XMB picture was not found. Choose another or press Clear."); return
        try:
            with open(SETTINGS, "w") as fh: json.dump({k: v for k, v in c.items() if k not in ("work", "clean")}, fh, indent=1)
        except OSError:
            pass                                                 # settings are a convenience; never block a build
        for dot, lab, note in self.rows: dot.configure(text="\u25cb", fg=DIM); lab.configure(fg=DIM); note.configure(text="")
        self.logw.configure(state="normal"); self.logw.delete("1.0", "end"); self.logw.configure(state="disabled")
        self.done_box.pack_forget(); self.output_dir = None
        self.bar["value"] = 0; self.bar["maximum"] = len(self.rows); self.done_steps = 0
        self.stop_flag = False; self.t0 = time.time()
        self.build_btn.configure(state="disabled"); self.stop_btn.configure(state="normal")
        self.status.configure(text="Building...")
        self.builder = Builder(c, log=lambda t: self.q.put(("log", t)), step=lambda i, s, n="": self.q.put(("step", i, s, n)),
                               stop=lambda: self.stop_flag)
        def work():
            try: self.q.put(("done", True, self.builder.run()))
            except BuildError as e: self.q.put(("done", False, str(e)))
            except Exception as e: self.q.put(("done", False, f"{type(e).__name__}: {e}"))
        self.worker = threading.Thread(target=work, daemon=True); self.worker.start()

    def _stop(self):
        self.stop_flag = True; self.status.configure(text="Stopping...")
        if self.builder: self.builder.cancel()

    def _close(self):                                            # closing mid-build: stop it and end AssetRipper / converters
        if self.worker and self.worker.is_alive():
            if not messagebox.askyesno("Temple Run Port", "A build is running. Stop it and quit?"): return
            self.stop_flag = True; self.builder.cancel()
        self.destroy()

    def _open(self):
        d = self.output_dir and os.path.dirname(self.output_dir)
        if d and os.path.isdir(d):
            if IS_WIN: os.startfile(d)
            else: subprocess.Popen(["open" if MAC else "xdg-open", d])

    # ------------------------------------------------------------------ copy to the Memory Stick
    def _copy(self):
        if not self.output_dir or not os.path.isfile(os.path.join(self.output_dir, "EBOOT.PBP")):
            messagebox.showerror("Copy to Memory Stick", "Build the game first."); return
        sticks = memory_sticks()
        root = None
        if len(sticks) == 1 and messagebox.askyesno("Copy to Memory Stick", f"Memory Stick found: {sticks[0]}\n\nCopy the game there?"):
            root = sticks[0]
        if root is None:
            if not sticks:
                messagebox.showinfo("Copy to Memory Stick", "No Memory Stick with a PSP folder was found.\n\nConnect the PSP in "
                                    "USB mode (Settings > USB Connection) or put the card in a card reader, then pick its drive "
                                    "in the next window.")
            elif len(sticks) > 1:
                messagebox.showinfo("Copy to Memory Stick", "Found: " + ", ".join(sticks) + "\n\nPick the one to copy to.")
            p = filedialog.askdirectory(title="Pick the Memory Stick (its drive, e.g. G:\\)", initialdir=sticks[0] if sticks else None)
            if not p: return
            root = stick_root(p)
        out = os.path.normcase(os.path.abspath(self.vars["out"].get() or os.path.join(HOME, "out")))
        if os.path.normcase(os.path.abspath(root)).startswith(out):
            messagebox.showerror("Copy to Memory Stick", "That is the output folder on this computer. Pick the Memory Stick's drive."); return
        target = os.path.join(root, "PSP", "GAME", GAME_FOLDER)
        if not os.path.isdir(os.path.join(root, "PSP")) and not messagebox.askyesno(
                "Copy to Memory Stick", f"{root} has no PSP folder, so it may not be a PSP Memory Stick.\n\nCopy there anyway?"):
            return
        self.copy_btn.configure(state="disabled", text="Copying..."); self.status.configure(text="Copying to the Memory Stick...")
        src = self.output_dir
        def work():
            try:
                bk = ""
                saves = [s for s in glob.glob(os.path.join(root, "PSP", "SAVEDATA", "TEMPLERUN*")) if os.path.isdir(s)]
                if saves:                                        # back the saves up to this computer first
                    bk = os.path.join(HOME, "save-backups", time.strftime("%Y-%m-%d_%H%M%S"))
                    for s in saves: shutil.copytree(s, os.path.join(bk, os.path.basename(s)))
                n = sync_folder(src, target)
                self.q.put(("copied", True, target, n, bk))
            except (OSError, BuildError) as e:
                self.q.put(("copied", False, target, str(e), ""))
        threading.Thread(target=work, daemon=True).start()

    def _copied(self, ok, target, info, bk):
        self.copy_btn.configure(state="normal", text="Copy to Memory Stick...")
        if ok:
            self.status.configure(text="Copied to the Memory Stick")
            self._log(f"\nCopied {info} files to {target}", "good")
            messagebox.showinfo("Copy to Memory Stick", f"Done: the game is in\n{target}\n\n"
                                + (f"Your saves were backed up to\n{bk}\n\n" if bk else "")
                                + "Eject the card safely (or leave USB mode) before unplugging it. On the PSP, find "
                                  "Temple Run under Game > Memory Stick.")
        else:
            self.status.configure(text="Copy failed")
            messagebox.showerror("Copy to Memory Stick", f"The copy failed:\n{info}\n\nYour saves were not changed. "
                                 "Check that the card is connected and has space, then try again.")

    # ------------------------------------------------------------------ queue pump (UI thread)
    def _log(self, t, tag=None):
        self.logw.configure(state="normal")
        if tag is None:
            tag = ("head" if t.startswith("\n== ") else "bad" if ("differs:" in t or "missing:" in t or "FAILED" in t)
                   else "warn" if "WARNING" in t else None)
        self.logw.insert("end", t + "\n", tag or ()); self.logw.see("end"); self.logw.configure(state="disabled")

    def _pump(self):
        try:
            while True:
                m = self.q.get_nowait()
                if m[0] == "log": self._log(m[1])
                elif m[0] == "apk":
                    _, key, gen, level, msg = m
                    if gen == self.check_gen.get(key): self._set_mark(key, level, msg)
                elif m[0] == "found": self._found(m[1], m[2])
                elif m[0] == "copied": self._copied(*m[1:])
                elif m[0] == "step":
                    _, i, s, n = m; dot, lab, note = self.rows[i]
                    if s == "run": dot.configure(text="\u25cf", fg=WARN); lab.configure(fg=TEXT); note.configure(text="running", fg=WARN)
                    elif s == "done":
                        dot.configure(text="\u2713", fg=OK); note.configure(text=n, fg=DIM)
                        self.done_steps += 1; self.bar["value"] = self.done_steps
                    elif s == "stop": dot.configure(text="\u2013", fg=DIM); note.configure(text="stopped", fg=DIM)
                    else: dot.configure(text="\u2715", fg=BAD); note.configure(text="failed", fg=BAD)
                elif m[0] == "done": self._finish(m[1], m[2])
        except queue.Empty:
            pass
        self.after(60, self._pump)

    def _finish(self, ok, info):
        secs = time.time() - self.t0
        self.build_btn.configure(state="normal"); self.stop_btn.configure(state="disabled")
        took = f"{secs:.0f} s" if secs < 120 else f"{secs / 60:.1f} min"
        if ok:
            self.output_dir = getattr(self.builder, "output_dir", None)
            self.status.configure(text=f"Done in {took}  \u2022  {info}")
            self._log(f"\nDone in {took}. The game is in {self.output_dir}", "good")
            a, _, b = info.partition(" ")[0].partition("/")
            full = a == b
            self.done_text.configure(text=(
                ("The build finished and was checked: every file matches the verified build.\n\n" if full else
                 f"The build finished, but only {info} files match the verified build (see Details); it may not work right.\n\n")
                + f"Copy the {GAME_FOLDER} folder to PSP/GAME on the Memory Stick: connect the card (PSP in USB mode, or a "
                  "card reader) and press the button below. Then on the PSP: Game > Memory Stick > Temple Run. "
                  "Saves and a paused run on the card are kept."))
            self.done_box.pack(fill="x", pady=(12, 0), before=self.details)
        elif info == "stopped":
            self.status.configure(text="Stopped"); self._log("\nStopped.", "bad")
        else:
            self.status.configure(text="Failed"); self._log("\nFAILED: " + info, "bad")
            messagebox.showerror("Build failed", info + "\n\nThe Details box has the full log. If both APKs show a green "
                                 "tick, try again with \"Start fresh\" ticked.")


if __name__ == "__main__":
    App().mainloop()
