# PSP Port Rebuild Kit

Builds the PSP homebrew port of Temple Run from the original Android APKs: a desktop app (Windows and macOS) that
extracts the Unity assets, converts them to PSP formats, compiles the EBOOT and writes a ready-to-copy
`PSP/GAME/TEMPLERUN` folder. The kit contains code and conversion recipes only; all game content comes from the APKs you
supply.

## APKs needed

| APK | Required | Used for |
| --- | --- | --- |
| **1.0.8** (`com.imangi.templerun` 1.0.8, build 11) | yes | world, menus, HUD, effects, sounds, music, death screens, objectives, path layout, monster |
| **1.6.x** (tested with 1.6.2, build 13) | yes | the playable characters and one objective missing from 1.0.8 |
| **1.9.6** | no | a sharper launcher icon for the XMB (falls back to the 1.0.8 icon) |

Other versions use a different Unity build and asset layout and are not supported.

## Requirements

None beyond the two APKs: the desktop apps include everything else.
- **AssetRipper 2.0.0** (GPL-3.0, [AssetRipper/AssetRipper](https://github.com/AssetRipper/AssetRipper)) is bundled and run
  in the background for the Unity extraction; its license ships next to it (`tools/AssetRipper`).
- **The PSP program** is precompiled (`prebuilt/`): the APK-derived tables live in `data/tables.bin` instead of the
  EBOOT, so one build of the code serves everyone, and the kit packs `EBOOT.PBP` itself. No PSP toolchain, no WSL.
- Running from source instead: Python 3.12 with `pip install UnityPy numpy pillow pygltflib`, then
  `python kit/fetch_tools.py` once to download AssetRipper.

## Usage

1. Download the app for your system from Releases (Windows, macOS Apple Silicon, macOS Intel) and unzip it.
   On macOS, right-click the app and choose **Open** the first time (it is unsigned).
2. Pick the 1.0.8 and 1.6.x APKs and an output folder. Optionally add the 1.9.6 APK and a 480x272 screenshot for the
   XMB background.
3. Press **Build**. Progress is shown per step; the first build takes several minutes (AssetRipper is the slow part,
   later builds reuse its export unless **Clean build** is ticked).
4. **Copy to Memory Stick...** copies the result to `PSP/GAME/TEMPLERUN` on a card (an existing save is kept), or copy
   the output folder yourself.

From source:

```
python kit/rebuild_gui.pyw          # the UI
python kit/fetch_tools.py            # once: downloads the pinned AssetRipper into tools/
python kit/rebuild.py --apk108 <1.0.8.apk> --apk16 <1.6.x.apk> [--apk196 <1.9.6.apk>] [--pic1 shot.png] [--clean]
```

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
