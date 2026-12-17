# Temple Run Port (PSP)

A port of Temple Run to the Sony PSP (homebrew, runs on custom firmware or in PPSSPP), and the desktop app that builds it.

The port is the full game: endless runner gameplay on the temple, plank and cliff paths, all power-ups, the store, the
seven characters, objectives, stats, options, music and sound, and saves in the PSP's Saved Data screen. It runs
smoothly on a real PSP (tested on a PSP-3000).

The game itself is not in this repo. The **Temple Run Port** app (Windows and macOS) builds it from two original Android
APKs you supply: it extracts the Unity assets, converts them to PSP formats, packs the EBOOT and writes a ready-to-copy
`PSP/GAME/TEMPLERUN` folder. Nothing else needs installing. This repo holds code and conversion recipes only.

## APK files needed

Two APKs are required. They must be single `.apk` files (not `.xapk` / `.apkm` split bundles). The
build is verified against these exact files; the SHA-256 lets you check yours is the same.

| | Version (code) | File it was tested with | Size | SHA-256 |
| --- | --- | --- | --- | --- |
| **Required** | 1.0.8 (11), armeabi-v7a | `com.imangi.templerun_1.0.8-11_minAPI7(armeabi-v7a)(nodpi)_apkmirror.com.apk` | 24,449,845 | `299edd4764c38bfc1fbe790fa0aedbb655ef8929d82706a245be88be634aca19` |
| **Required** | 1.6.2 (13), armeabi-v7a + x86 | `com.imangi.templerun_1.6.2-13_minAPI9(armeabi-v7a,x86)(nodpi)_apkmirror.com.apk` | 34,968,777 | `d49654b957e6c559a6f6996a528b50628b1013bb42dbb513b4956ecbe595a9ec` |

What each one supplies:
- **1.0.8**: the world (meshes, textures, lightmaps, water), menus, HUD, effects, title screen, sounds, music, death
  screens, objectives, path layout, the Conquistador rig and the monster.
- **1.6.2**: the seven playable characters, the Glitch objective (not registered in 1.0.8) and the launcher idol used
  in the XMB icon.

Why two: later versions re-encode the world textures and change the mesh data, so a build from 1.6.x alone would look
slightly different (tested: only 1 of 110 world meshes and 24 of 66 world textures came out identical). 1.0.8 keeps the
original world; 1.6.2 is the earliest version with all the characters. Other versions are not supported (1.6.1 is
untested; 1.19 and later ship as split bundles built with a newer Unity).

To check a file: `certutil -hashfile <file.apk> SHA256` (Windows) or `shasum -a 256 <file.apk>` (macOS).

## Directions

You need the two APK files above, about 1.2 GB of free disk space, and a PSP with custom firmware (or PPSSPP).

1. Download the app for your computer from this repo's **Releases**: `TempleRunPort-windows.zip`,
   `TempleRunPort-macos-arm64.zip` (Apple Silicon) or `TempleRunPort-macos-x64.zip` (Intel Mac), and unzip it.
2. Start it:
   - Windows: open the `Temple Run Port` folder and run `Temple Run Port.exe`.
   - macOS: right-click `Temple Run Port.app` and choose **Open** (needed the first time: the app is unsigned).
3. **Step 1, the APKs.** On first start the app looks for them in Downloads, Desktop, Documents and your home folder
   (**Find them for me** searches again); otherwise use **Browse...**. Each file is checked as soon as it is picked: a
   green tick means it is the exact tested file. A file in the wrong box, a `.xapk` bundle, a damaged download or another
   version is named under the box. Untested files can still be built after a warning.
4. **Step 2, the output folder**: where the game is written (default `TempleRunPort/out` in your home folder). Optional:
   an **XMB picture** (any screenshot; scaled and cropped to 480x272), otherwise a dark card with the logo.
5. **Step 3, Build.** About 30 seconds the first time and 10 seconds after that on a recent PC (the extracted APKs are reused; tick
   **Start fresh** only if a build went wrong). Independent steps run side by side. The build ends by checking every
   file against the verified build: `282/282` means it is exactly right.
6. **Step 4, Copy to Memory Stick.** Connect the PSP in USB mode or put the card in a reader and press the button: the
   app finds the card itself (any drive with a PSP folder) and copies to `PSP/GAME/TEMPLERUN`, game data first and the
   EBOOT last. Old files from an earlier build are removed; saves and a paused run are kept. Or copy
   `<output>/PSP/GAME/TEMPLERUN` there yourself. Then on the PSP: Game > Memory Stick > Temple Run.

**Saves.** Progress is kept by the PSP's save utility in two copies, `PSP/SAVEDATA/TEMPLERUNSAVE` and `TEMPLERUNSAVEB`
(both show under Saved Data). They are written in turn and each carries a checksum, so a power cut or a pulled card
during a save can only damage the older copy; the game loads the newest good one. If a save can't be read at all (card
error), the game won't write over it that session. Saves from earlier builds are picked up and converted. A run paused
with HOME > Quit is kept in `PSP/GAME/TEMPLERUN/run.sav`. Rebuilding or copying never deletes either, and
**Copy to Memory Stick** first backs the save folders up to `TempleRunPort/save-backups`.

The work folder (`TempleRunPort/work`) holds the extracted APKs between builds (about 700 MB); delete it to free space.

### From source

```
pip install UnityPy numpy pillow pygltflib     # Python 3.12
python kit/fetch_tools.py                      # once: downloads the pinned AssetRipper into tools/
python kit/rebuild_gui.pyw                     # the UI, or the command line:
python kit/rebuild.py --apk108 <1.0.8.apk> --apk16 <1.6.2.apk> [--pic1 shot.png] [--clean]
```

## What is bundled

- **AssetRipper 2.0.0** (GPL-3.0, [AssetRipper/AssetRipper](https://github.com/AssetRipper/AssetRipper)) runs in the
  background for the Unity extraction; its license ships next to it (`tools/AssetRipper`).
- **The PSP program**, precompiled (`prebuilt/`). The APK-derived tables live in `data/tables.bin` instead of the EBOOT,
  so one build of the code serves everyone and the kit packs `EBOOT.PBP` itself: no PSP toolchain, no WSL.
- Python and the converter libraries (UnityPy, NumPy, Pillow, pygltflib).

## How it works

The port is a native PSP engine written in C on pspsdk (`psp/engine`, `psp/runner`): GU rendering with swizzled
palettized textures, per-vertex fog and lightmapped world meshes, skinned characters, a software audio mixer with MP3
music streaming, and the game logic rewritten from the decompiled Unity scripts. The data side is a set of Python
converters (`pipeline/`) that turn the Unity assets into compact PSP formats. A build runs them in this order:

1. **Extract**: unzip the APKs; AssetRipper exports the 1.0.8 Unity project (scripts, prefabs, resources) and its
   primary content (textures, glTF meshes, audio), plus the 1.6.x scripts.
2. **World**: meshes become `.pmsh` (16-bit packed vertices, lightmap UVs, split into atlas quarters), long edges are
   subdivided so the PSP's GE does not cull big triangles near the camera, and textures become `.ptex` (power-of-two,
   4/8-bit palette, swizzled, optional mip levels) at sizes chosen per texture to fit the PSP's memory.
3. **UI**: menu, HUD, effect, pickup and store art is packed into atlases with lookup tables; the title screen is
   assembled from the main-menu atlas.
4. **Game data**: death screens, objectives and the path-piece layout are read from the Unity text assets, scripts and
   prefabs into `data/tables.bin`, which the engine loads at start-up.
5. **Characters**: skinned meshes and their animation clips are baked to a bone/keyframe format for each runner and the
   monster.
6. **Audio**: sound effects become mono 16-bit PCM at their native rate; the music tracks are kept as MP3.
7. **Verify**: every output file is hashed against `recipe/expected.json` (a known-good build, 282 files); the log
   reports how many match.
8. **Pack**: files are zlib-compressed where that saves space (the engine inflates them on load), the XMB icons are made,
   and `EBOOT.PBP` is packed from the precompiled program, `PARAM.SFO` and the icons.

## Layout

```
kit/        rebuild.py (build driver), rebuild_gui.pyw (desktop UI), pbp.py (EBOOT packer), fetch_tools.py (AssetRipper)
pipeline/   the converters (each usable on its own, see its docstring)
psp/        engine and runner source
prebuilt/   the compiled program (DATA.PSP, PARAM.SFO); after changing psp/, refresh it with scripts/build_core.sh
recipe/     textures.json (per-texture settings), content.json (mesh / sound lists), expected.json (reference hashes)
app.spec    PyInstaller spec for the desktop apps
```

New app builds: push a `v*` tag and GitHub Actions builds the Windows and macOS apps and attaches them to a release.
