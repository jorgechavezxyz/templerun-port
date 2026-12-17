"""Rewrite the lightmapped .pmsh files with their lightmap UVs (PMSH version 2) for the per-pixel lightmap pass.

The original "Temple Run/Terrain (Opaque)" shader draws albedo(UV0) * _Lightmap(UV1). The PSP has one texture unit, so the
runner draws those meshes twice: the albedo, then the lightmap multiplied on top (gfx_draw_mesh, second pass). This replaces
lightmap_bake.py, which sampled the lightmap once per vertex and lost nearly all of its detail on these low-poly meshes.
Only meshes whose materials are the two temple atlases are rewritten (same rule as lightmap_bake.py).
Also writes tex/lightMapTexture.ptex (512 x 512, mip levels).

Usage: lightmap_uv.py EXPORT_DIR ASSET_DIR
  EXPORT_DIR  AssetRipper export with the .glb files and Assets/Texture2D/lightMapTexture.png
  ASSET_DIR   psp_assets/tr-1.0.8 (mesh/*.pmsh updated in place, tex/ gets the lightmap)
"""
import argparse, glob, os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mesh2psp, tex2psp, unity_uv
from lightmap_bake import LIT, textures_of

def main():
    ap = argparse.ArgumentParser(); ap.add_argument("export"); ap.add_argument("assets")
    a = ap.parse_args()
    glbs = {os.path.splitext(os.path.basename(p))[0]: p for p in glob.glob(os.path.join(a.export, "**", "*.glb"), recursive=True)}
    done = skipped = 0
    for pm in sorted(glob.glob(os.path.join(a.assets, "mesh", "*.pmsh"))):
        name = os.path.splitext(os.path.basename(pm))[0]
        if name not in glbs or not textures_of(pm) <= LIT:
            continue
        tmp = pm + ".tmp"
        nv, _, _ = mesh2psp.convert(glbs[name], tmp, lm_uv=True, uv_fix=unity_uv.source(name))
        os.replace(tmp, pm); done += 1
    lm = os.path.join(a.export, "Assets", "Texture2D", "lightMapTexture.png")
    print("lightmap", tex2psp.convert(lm, os.path.join(a.assets, "tex", "lightMapTexture.ptex"), 512, mips=True))
    print("rewrote", done, "meshes;", skipped, "skipped")

if __name__ == "__main__":
    main()
