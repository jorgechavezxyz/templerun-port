"""Split the two 1024 x 1024 temple atlases into four 512 x 512 quarters, so the PSP (max 512 per texture) shows them at full
resolution, and move the mesh triangles onto the quarters.

- tex/<Atlas>_q0..q3.ptex: quarter (qx + 2 * qy, qy counted from the top), 8-bit CLUT each (own palette), mip levels, clamp.
- every .pmsh submesh that uses an atlas is split into up to five submeshes: one per quarter (UVs remapped u' = 2u - qx,
  v' = 2v - qy) and the rest (triangles that cross a quarter boundary, about 1 %), which keep the 512 downscaled atlas.
  Vertices are duplicated where a vertex is shared by triangles of different groups; the lightmap-UV copy of PMSH v2
  is duplicated with them.
Run after lightmap_uv.py. Idempotent: submeshes already named _qN are left alone.

Usage: atlas_split.py EXPORT_DIR ASSET_DIR
"""
import argparse, glob, os, struct, sys
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tex2psp

ATLAS = {"Temple_Run_Material": "wallTexture.png", "Temple_Run_Trees_Material": "treeTexture.png"}
VT = np.dtype([("u", "<f4"), ("v", "<f4"), ("c", "<u4"), ("p", "<f4", 3)])

def split_mesh(path):
    b = open(path, "rb").read()
    ver, ns, nv, ni = struct.unpack_from("<HHII", b, 4)
    off = 40 + 40 * ns
    subs = [(b[40 + 40 * i:72 + 40 * i].split(b"\0")[0].decode(),) + struct.unpack_from("<II", b, 72 + 40 * i) for i in range(ns)]
    if not any(n in ATLAS for n, _, _ in subs):
        return 0
    V = np.frombuffer(b, VT, nv, off)
    I = np.frombuffer(b, "<u2", ni, off + 24 * nv).astype(np.int64)
    L = None
    if ver >= 2:
        lo = (off + 24 * nv + 2 * ni + 3) & ~3
        L = np.frombuffer(b, VT, nv, lo)
    nV, nL, nI, nsubs = [], [], [], []
    remap = {}
    def emit(name, tris, q):
        start = len(nI)
        for t in tris:
            for k in t:
                key = (int(k), q)
                j = remap.get(key)
                if j is None:
                    v = V[k].copy()
                    if q >= 0:
                        v["u"] = v["u"] * 2 - (q & 1); v["v"] = v["v"] * 2 - (q >> 1)
                    j = remap[key] = len(nV); nV.append(v)
                    if L is not None: nL.append(L[k])
                nI.append(j)
        if len(nI) > start: nsubs.append((name, start, len(nI) - start))
    for name, s, c in subs:
        t = I[s:s + c].reshape(-1, 3)
        if name not in ATLAS:
            emit(name, t, -1); continue
        u = V["u"][t]; v = V["v"][t]
        qx = (u >= 0.5).astype(int); qy = (v >= 0.5).astype(int)
        inside = (u >= 0).all(1) & (u <= 1).all(1) & (v >= 0).all(1) & (v <= 1).all(1)   # tiled UVs need the repeating full atlas
        same = (qx.min(1) == qx.max(1)) & (qy.min(1) == qy.max(1)) & inside
        q = qx[:, 0] + 2 * qy[:, 0]
        for qq in range(4):
            emit(f"{name}_q{qq}", t[same & (q == qq)], qq)
        emit(name, t[~same], -1)
    if len(nV) > 65535:
        print("too many vertices, kept:", path); return 0
    NV = np.array(nV, VT); NI = np.array(nI, "<u2")
    with open(path, "wb") as f:
        f.write(b"PMSH" + struct.pack("<HHII", ver, len(nsubs), len(NV), len(NI)))
        f.write(b[16:40])                                   # bounds unchanged
        for name, s, c in nsubs:
            f.write(struct.pack("<32sII", name.encode()[:31], s, c))
        f.write(NV.tobytes()); f.write(NI.tobytes())
        if L is not None:
            if (len(NI) * 2) % 4: f.write(b"\0\0")
            f.write(np.array(nL, VT).tobytes())
    return 1

def main():
    ap = argparse.ArgumentParser(); ap.add_argument("export"); ap.add_argument("assets")
    a = ap.parse_args()
    for name, png in ATLAS.items():
        img = Image.open(os.path.join(a.export, "Assets", "Texture2D", png)).convert("RGBA")
        h = img.size[0] // 2
        for q in range(4):
            x, y = (q & 1) * h, (q >> 1) * h
            tex2psp.convert(img.crop((x, y, x + h, y + h)), os.path.join(a.assets, "tex", f"{name}_q{q}.ptex"), 512, mips=True, clamp=True)
        print(name, "quarters", h, "px")
    n = sum(split_mesh(p) for p in sorted(glob.glob(os.path.join(a.assets, "mesh", "*.pmsh"))))
    print("split", n, "meshes")

if __name__ == "__main__":
    main()
