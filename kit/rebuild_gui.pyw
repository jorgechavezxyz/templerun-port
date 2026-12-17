"""Desktop UI for kit/rebuild.py. Pick your APKs and AssetRipper, press Build. Settings are kept in kit/settings.json
(git-ignored: it holds paths on this machine)."""
import glob, json, os, queue, runpy, shutil, subprocess, sys, threading, time

if len(sys.argv) > 2 and sys.argv[1] == "--run-script":      # packaged app: run one pipeline script in this process
    script = sys.argv[2]; sys.argv = sys.argv[2:]; sys.path.insert(0, os.path.dirname(script))
    if sys.stdout is None: sys.stdout = open(1, "w", encoding="utf-8", errors="replace", closefd=False)   # windowed bootloader
    if sys.stderr is None: sys.stderr = sys.stdout
    sys.stdout.reconfigure(line_buffering=True); runpy.run_path(script, run_name="__main__"); sys.exit(0)

import tkinter as tk
from tkinter import filedialog, messagebox, ttk

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from rebuild import Builder, BuildError, ROOT, HOME, IS_WIN

os.makedirs(HOME, exist_ok=True)
SETTINGS = os.path.join(HOME, "kit_settings.json") if HOME != ROOT else os.path.join(ROOT, "kit", "settings.json")
MAC = sys.platform == "darwin"

BG, PANEL, FIELD, LINE = "#16181d", "#1e2128", "#262a33", "#323743"
TEXT, DIM, ACCENT, OK, BAD, WARN = "#e6e8ee", "#8a90a0", "#5b8cff", "#3ecf8e", "#ff6b6b", "#f5b041"
UIF = "Segoe UI" if IS_WIN else ("Helvetica Neue" if MAC else "DejaVu Sans")
FONT, MONO = (UIF, 10 if IS_WIN else 12), (("Cascadia Mono", 9) if IS_WIN else ("Menlo", 11) if MAC else ("DejaVu Sans Mono", 9))

FIELDS = [   # key, label, kind, required, hint
    ("apk108", "Base APK (1.0.8)", "file", True, "world, menus, sounds, data"),
    ("apk16", "Characters APK (1.6.x)", "file", True, "the seven runners, the Glitch objective, the icon"),
    ("pic1", "XMB background", "image", False, "optional: a screenshot of the port"),
    ("out", "Output folder", "dir", True, "gets PSP/GAME/TEMPLERUN"),
]


class App(tk.Tk):
    def __init__(self):
        super().__init__()
        self.title("Temple Run Port"); self.configure(bg=BG); self.geometry("1020x700"); self.minsize(900, 600)
        self.cfg = {"out": os.path.join(HOME, "out"), "clean": False}
        try: self.cfg.update(json.load(open(SETTINGS)))
        except Exception: pass
        self.cfg.pop("assetripper", None); self.cfg.pop("apk196", None)   # bundled AssetRipper; 1.9.6 no longer used
        self.q = queue.Queue(); self.worker = None; self.stop_flag = False; self.t0 = 0
        self._style(); self._layout(); self.after(60, self._pump)
        self.protocol("WM_DELETE_WINDOW", self._close)

    def _close(self):                                            # closing mid-build: stop it and end AssetRipper / converters
        if self.worker and self.worker.is_alive():
            if not messagebox.askyesno("Temple Run Port", "A build is running. Stop it and quit?"): return
            self.stop_flag = True; self.builder.cancel()
        self.destroy()

    # ------------------------------------------------------------------ look
    def _style(self):
        s = ttk.Style(self); s.theme_use("clam")
        s.configure(".", background=BG, foreground=TEXT, font=FONT, bordercolor=LINE, lightcolor=LINE, darkcolor=LINE)
        s.configure("Panel.TFrame", background=PANEL)
        s.configure("TLabel", background=PANEL, foreground=TEXT)
        s.configure("Dim.TLabel", background=PANEL, foreground=DIM, font=(UIF, 9))
        s.configure("Head.TLabel", background=BG, foreground=TEXT, font=(UIF, 17, "bold"))
        s.configure("Sub.TLabel", background=BG, foreground=DIM)
        s.configure("Sec.TLabel", background=PANEL, foreground=DIM, font=(UIF, 9, "bold"))
        s.configure("TEntry", fieldbackground=FIELD, foreground=TEXT, insertcolor=TEXT, bordercolor=LINE, padding=5)
        s.map("TEntry", bordercolor=[("focus", ACCENT)])
        s.configure("TButton", background=FIELD, foreground=TEXT, padding=(10, 5), borderwidth=0)
        s.map("TButton", background=[("active", LINE), ("disabled", PANEL)], foreground=[("disabled", DIM)])
        s.configure("Accent.TButton", background=ACCENT, foreground="#ffffff", font=(UIF, 10, "bold"), padding=(18, 8))
        s.map("Accent.TButton", background=[("active", "#4a7af0"), ("disabled", LINE)])
        s.configure("TCheckbutton", background=PANEL, foreground=TEXT, indicatorbackground=FIELD, indicatorforeground=ACCENT)
        s.map("TCheckbutton", background=[("active", PANEL)], indicatorbackground=[("selected", FIELD)])
        s.configure("Horizontal.TProgressbar", troughcolor=FIELD, background=ACCENT, bordercolor=FIELD, lightcolor=ACCENT, darkcolor=ACCENT, thickness=6)

    def _layout(self):
        head = tk.Frame(self, bg=BG); head.pack(fill="x", padx=22, pady=(18, 10))
        ttk.Label(head, text="Temple Run Port", style="Head.TLabel").pack(anchor="w")
        ttk.Label(head, text="Rebuilds your personal PSP port from the APKs you own. Private use only, not for distribution.",
                  style="Sub.TLabel").pack(anchor="w", pady=(2, 0))
        body = tk.Frame(self, bg=BG); body.pack(fill="both", expand=True, padx=22, pady=(0, 18))
        body.columnconfigure(0, weight=0, minsize=430); body.columnconfigure(1, weight=1); body.rowconfigure(0, weight=1)

        left = ttk.Frame(body, style="Panel.TFrame", padding=16); left.grid(row=0, column=0, sticky="nsew", padx=(0, 14))
        ttk.Label(left, text="INPUTS", style="Sec.TLabel").pack(anchor="w", pady=(0, 6))
        self.vars = {}
        for key, label, kind, req, hint in FIELDS:
            row = ttk.Frame(left, style="Panel.TFrame"); row.pack(fill="x", pady=4)
            top = ttk.Frame(row, style="Panel.TFrame"); top.pack(fill="x")
            ttk.Label(top, text=label + ("" if req else "  (optional)")).pack(side="left")
            ttk.Label(top, text=hint, style="Dim.TLabel").pack(side="right")
            line = ttk.Frame(row, style="Panel.TFrame"); line.pack(fill="x", pady=(3, 0))
            v = tk.StringVar(value=self.cfg.get(key) or ""); self.vars[key] = v
            ttk.Entry(line, textvariable=v).pack(side="left", fill="x", expand=True)
            ttk.Button(line, text="Browse", command=lambda k=key, t=kind: self._browse(k, t)).pack(side="left", padx=(6, 0))
        opts = ttk.Frame(left, style="Panel.TFrame"); opts.pack(fill="x", pady=(14, 0))
        ttk.Label(opts, text="OPTIONS", style="Sec.TLabel").pack(anchor="w", pady=(0, 4))
        self.clean = tk.BooleanVar(value=self.cfg.get("clean", False))
        ttk.Checkbutton(opts, text="Clean build (re-extract the APKs from scratch)", variable=self.clean).pack(anchor="w", pady=2)


        acts = ttk.Frame(left, style="Panel.TFrame"); acts.pack(fill="x", side="bottom", pady=(16, 0))
        self.build_btn = ttk.Button(acts, text="Build", style="Accent.TButton", command=self._build); self.build_btn.pack(side="left")
        self.stop_btn = ttk.Button(acts, text="Stop", command=self._stop, state="disabled"); self.stop_btn.pack(side="left", padx=8)
        self.copy_btn = ttk.Button(acts, text="Copy to Memory Stick...", command=self._copy, state="disabled"); self.copy_btn.pack(side="right")
        self.open_btn = ttk.Button(acts, text="Open output", command=self._open, state="disabled"); self.open_btn.pack(side="right", padx=8)

        right = ttk.Frame(body, style="Panel.TFrame", padding=16); right.grid(row=0, column=1, sticky="nsew")
        hdr = ttk.Frame(right, style="Panel.TFrame"); hdr.pack(fill="x")
        ttk.Label(hdr, text="PIPELINE", style="Sec.TLabel").pack(side="left")
        self.status = ttk.Label(hdr, text="Ready", style="Dim.TLabel"); self.status.pack(side="right")
        self.bar = ttk.Progressbar(right, mode="determinate", style="Horizontal.TProgressbar"); self.bar.pack(fill="x", pady=(8, 10))
        self.step_box = tk.Frame(right, bg=PANEL); self.step_box.pack(fill="x")
        self.rows = []
        for i, (name, _) in enumerate(Builder(self._collect(quiet=True)).steps):
            r = tk.Frame(self.step_box, bg=PANEL); r.pack(fill="x", pady=1)
            dot = tk.Label(r, text="\u25cb", fg=DIM, bg=PANEL, font=(UIF, 10), width=2); dot.pack(side="left")
            lab = tk.Label(r, text=name, fg=DIM, bg=PANEL, font=FONT, anchor="w"); lab.pack(side="left")
            note = tk.Label(r, text="", fg=DIM, bg=PANEL, font=(UIF, 9)); note.pack(side="right")
            self.rows.append((dot, lab, note))
        lf = tk.Frame(right, bg=LINE); lf.pack(fill="both", expand=True, pady=(12, 0))
        self.logw = tk.Text(lf, bg="#111317", fg="#c9cdd6", insertbackground=TEXT, font=MONO, relief="flat", wrap="none",
                            padx=10, pady=8, borderwidth=0, highlightthickness=0)
        sb = ttk.Scrollbar(lf, command=self.logw.yview); self.logw.configure(yscrollcommand=sb.set)
        sb.pack(side="right", fill="y"); self.logw.pack(fill="both", expand=True, padx=1, pady=1)
        self.logw.tag_configure("head", foreground=TEXT, font=(MONO[0], 9, "bold"))
        self.logw.tag_configure("bad", foreground=BAD); self.logw.tag_configure("good", foreground=OK)
        self.logw.configure(state="disabled")

    # ------------------------------------------------------------------ actions
    def _browse(self, key, kind):
        cur = self.vars[key].get(); start = os.path.dirname(cur) if cur else os.path.expanduser("~")
        if kind == "dir": p = filedialog.askdirectory(initialdir=cur or start)
        elif kind == "exe": p = filedialog.askopenfilename(initialdir=start, filetypes=[("Programs", "*.exe"), ("All", "*.*")] if IS_WIN else [("All", "*")])
        elif kind == "image": p = filedialog.askopenfilename(initialdir=start, filetypes=[("Images", "*.png *.jpg *.jpeg"), ("All", "*.*")])
        else: p = filedialog.askopenfilename(initialdir=start, filetypes=[("Android packages", "*.apk"), ("All", "*.*")])
        if p: self.vars[key].set(os.path.normpath(p))

    def _collect(self, quiet=False):
        c = dict(self.cfg)
        if not quiet:
            for k, v in self.vars.items(): c[k] = v.get().strip() or None
            c["clean"] = self.clean.get()
        c.setdefault("out", os.path.join(HOME, "out")); c["out"] = c["out"] or os.path.join(HOME, "out")
        c["work"] = os.path.join(HOME, "work")
        return c

    def _build(self):
        c = self._collect(); self.cfg = c
        try:
            with open(SETTINGS, "w") as fh: json.dump({k: v for k, v in c.items() if k != "work"}, fh, indent=1)
        except OSError: pass                                     # settings are a convenience; never block a build
        for dot, lab, note in self.rows: dot.configure(text="\u25cb", fg=DIM); lab.configure(fg=DIM); note.configure(text="")
        self.logw.configure(state="normal"); self.logw.delete("1.0", "end"); self.logw.configure(state="disabled")
        self.bar["value"] = 0; self.bar["maximum"] = len(self.rows); self.stop_flag = False; self.t0 = time.time()
        self.build_btn.configure(state="disabled"); self.stop_btn.configure(state="normal")
        self.open_btn.configure(state="disabled"); self.copy_btn.configure(state="disabled")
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

    def _out_dir(self):
        return getattr(getattr(self, "builder", None), "output_dir", None)

    def _open(self):
        d = self._out_dir()
        if d and os.path.isdir(d):
            if IS_WIN: os.startfile(d)
            else: subprocess.Popen(["open" if MAC else "xdg-open", d])

    def _copy(self):
        d = self._out_dir()
        dst = filedialog.askdirectory(title="Pick the Memory Stick (its root, e.g. G:\\)")
        if not d or not dst: return
        if os.path.normcase(os.path.abspath(dst)).startswith(os.path.normcase(os.path.abspath(self.cfg.get("out") or ""))):
            messagebox.showerror("Copy to Memory Stick", "That is the output folder. Pick the Memory Stick's drive."); return
        target = os.path.join(dst, "PSP", "GAME", os.path.basename(d))
        if not messagebox.askyesno("Copy to Memory Stick", f"Copy the build to\n{target}\n\nFiles already there are replaced; your save (run.sav) is kept."):
            return
        try:
            # Back up the game's save folders from the stick first (kept on this computer, one folder per copy).
            saves = [s for s in glob.glob(os.path.join(dst, "PSP", "SAVEDATA", "TEMPLERUN*")) if os.path.isdir(s)]
            bk = ""
            if saves:
                bk = os.path.join(HOME, "save-backups", time.strftime("%Y-%m-%d_%H%M%S"))
                for s in saves: shutil.copytree(s, os.path.join(bk, os.path.basename(s)))
            os.makedirs(target, exist_ok=True)
            n = 0
            for r, _, fs in os.walk(d):
                o = os.path.join(target, os.path.relpath(r, d)); os.makedirs(o, exist_ok=True)
                for f in fs:
                    a, b = os.path.join(r, f), os.path.join(o, f)
                    shutil.copy2(a, b)
                    if os.path.getsize(a) != os.path.getsize(b): raise OSError(f"{b} was not written completely")
                    n += 1
        except OSError as e:
            messagebox.showerror("Copy to Memory Stick", f"The copy failed:\n{e}\n\nThe save data was not touched. Check the card and try again.")
            return
        messagebox.showinfo("Copy to Memory Stick", f"Copied {n} files." + (f"\n\nYour save was backed up to\n{bk}" if bk else ""))

    # ------------------------------------------------------------------ queue pump (UI thread)
    def _log(self, t, tag=None):
        self.logw.configure(state="normal")
        if tag is None: tag = "head" if t.startswith("\n== ") else ("bad" if "differs:" in t or "missing:" in t or "FAILED" in t else None)
        self.logw.insert("end", t + "\n", tag or ()); self.logw.see("end"); self.logw.configure(state="disabled")

    def _pump(self):
        try:
            while True:
                m = self.q.get_nowait()
                if m[0] == "log": self._log(m[1])
                elif m[0] == "step":
                    _, i, s, n = m; dot, lab, note = self.rows[i]
                    if s == "run": dot.configure(text="\u25cf", fg=WARN); lab.configure(fg=TEXT); note.configure(text="running", fg=WARN)
                    elif s == "done": dot.configure(text="\u2713", fg=OK); note.configure(text=n, fg=DIM); self.bar["value"] = i + 1
                    elif s == "skip": dot.configure(text="\u2013", fg=DIM); note.configure(text="skipped", fg=DIM); self.bar["value"] = i + 1
                    else: dot.configure(text="\u2715", fg=BAD); note.configure(text="failed", fg=BAD)
                elif m[0] == "done":
                    ok, info = m[1], m[2]; mins = (time.time() - self.t0) / 60
                    self.build_btn.configure(state="normal"); self.stop_btn.configure(state="disabled")
                    if ok:
                        self.status.configure(text=f"Done in {mins:.1f} min  \u2022  {info}")
                        self._log(f"\nDone in {mins:.1f} min. Output: {self._out_dir()}", "good")
                        self.open_btn.configure(state="normal"); self.copy_btn.configure(state="normal")
                    else:
                        self.status.configure(text="Failed"); self._log("\nFAILED: " + info, "bad")
        except queue.Empty:
            pass
        self.after(60, self._pump)


if __name__ == "__main__":
    App().mainloop()
