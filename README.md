# PSP port rebuild kit (private)

My backup for rebuilding my personal PSP port from the APKs I own, if the working copy is ever lost.
**Private: not for distribution.** This repo has no game assets: code, converters and recipes only. Every texture, mesh,
sound, string and icon is pulled from my own APKs at build time. Keep it a private repo and never publish a built copy.

## What it needs

| Input | Used for |
| --- | --- |
| 1.0.8 APK (`com.imangi.templerun_1.0.8-11 ...apk`) | world, menus, HUD, sounds, music, death screens, objectives, path data, Conquistador rig, monster |
| 1.6.x APK (verified with 1.6.2) | the seven playable characters, the Glitch objective |
| 1.9.6 APK (optional) | sharper launcher idol for ICON0 (falls back to the 1.0.8 icon) |
| AssetRipper (free GUI build, headless mode) | Unity extraction (UnityProject + PrimaryContent exports) |
| Python 3.12 with `UnityPy numpy pillow pygltflib` | the converters |
| WSL Ubuntu with pspdev (`/etc/profile.d/pspdev.sh`) | compiling the EBOOT (optional: untick it to build only the data) |
| Optional PIC1 screenshot | XMB background (otherwise a plain logo card) |

## Use

Double-click `kit/rebuild_gui.pyw` (or `python kit/rebuild_gui.pyw`), fill in the inputs, press **Build**.
Output: `out/PSP/GAME/TEMPLERUN/`. **Copy to Memory Stick...** copies it to a card and keeps the save.

CLI equivalent:

```
python kit/rebuild.py --apk108 <1.0.8.apk> --apk16 <1.6.2.apk> --apk196 <1.9.6.apk> --assetripper <AssetRipper.GUI.Free.exe> [--pic1 shot.png] [--no-eboot] [--clean]
```

`work/` keeps the extractions between runs (AssetRipper is the slow part); tick **Clean build** to redo them.

## What the build does

1. Unpack the APKs; AssetRipper exports 1.0.8 (UnityProject + PrimaryContent) and 1.6.x (UnityProject, for one script).
2. `convert_all` → meshes and textures at 128, wall/tree atlases at 512 and terrain at 256 with mips, `lightmap_uv`,
   `atlas_split`; the 109 path meshes plus `make_water` go through `subdiv_pmsh` (packed v3); the 66 textures are
   converted per `recipe/textures.json` (size, mips, clamp, legacy quantizer).
3. `ui2psp`, `hud2psp`, `fx2psp` (fx + pk), `store2psp`; `title2psp` (MainMenu2x crops + the two hand touch-ups).
4. `death2psp`, `objectives2psp --extra <1.6.x RecordManager.cs>` (adds the Glitch), `path2psp` → C data for the runner.
5. `chars2psp` (1.6.x), `skin2psp 9` (Conquistador) and `skin2psp 14` (monster) with `--legacy-tex`.
6. Sounds: `snd_native.rebuild` (the 44.1 kHz encode, then PSN2 at the native rate with the fitted gain); music copied.
7. **Verify**: every file is hashed against `recipe/expected.json`, taken from the verified build of 2026-12-16
   (281 files). The log prints `N/281 byte-identical`.
8. `zpack` (lossless zlib), icons, `make RELEASE=1` in WSL, then assemble the output folder.

## Layout

```
kit/        rebuild.py (pipeline driver), rebuild_gui.pyw (UI)
pipeline/   converters (also usable one by one, see each file's docstring)
psp/        engine + runner source (the generated *data.c files come from step 4)
recipe/     textures.json, content.json (mesh/sound lists), expected.json (hashes of the verified build)
```

The working project this was taken from also has `PORT_PLAN.md` with the full history of the port.
