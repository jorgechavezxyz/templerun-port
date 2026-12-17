"""Bake the original temple lightmap into .pmsh vertex colours.

The original "Temple Run/Terrain (Opaque)" shader draws albedo(UV0) * _Lightmap(UV1) and ignores vertex colours.
The PSP has one texture unit, so the lightmap is sampled per vertex here and stored in the vertex colour;
the runner's GU_TFX_MODULATE then gives albedo * lightmap. Only meshes whose materials are the two temple
atlases are baked (coins and others keep their own shading).

Usage: lightmap_bake.py EXPORT_DIR MESH_DIR [--gain 2.0]
  EXPORT_DIR  AssetRipper export folder (has Assets/Texture2D/lightMapTexture.png and the .glb files)
  MESH_DIR    folder of .pmsh files to update in place (each needs a .glb of the same basename)
--gain 2.0 follows the material's _EmissionLM = 2 (Unity lightmaps of this era are stored at half brightness).
"""
import argparse, glob, os, struct, sys
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import mesh2psp

LIT = {"Temple_Run_Material", "Temple_Run_Trees_Material"}

def textures_of(pmsh):
    b = open(pmsh, "rb").read()
    ns = struct.unpack_from("<H", b, 6)[0]
    return {b[40 + 40 * i: 40 + 40 * i + 32].split(b"\0")[0].decode() for i in range(ns)}

def main():
    ap = argparse.ArgumentParser(); ap.add_argument("export"); ap.add_argument("meshes")
    ap.add_argument("--gain", type=float, default=2.0)
    a = ap.parse_args()
    lm = np.array(Image.open(os.path.join(a.export, "Assets", "Texture2D", "lightMapTexture.png")).convert("RGB"), np.float32)
    glbs = {os.path.splitext(os.path.basename(p))[0]: p for p in glob.glob(os.path.join(a.export, "**", "*.glb"), recursive=True)}
    done = 0
    for pm in sorted(glob.glob(os.path.join(a.meshes, "*.pmsh"))):
        name = os.path.splitext(os.path.basename(pm))[0]
        if name not in glbs or not textures_of(pm) <= LIT:
            continue
        tmp = pm + ".tmp"
        nv, _, _ = mesh2psp.convert(glbs[name], tmp, lightmap=lm, lm_gain=a.gain)
        if mesh2psp.read(pm)["vertices"] != nv:
            os.remove(tmp); print("skipped (vertex count differs):", name); continue
        os.replace(tmp, pm); done += 1
    print("baked", done, "meshes")

if __name__ == "__main__":
    main()
