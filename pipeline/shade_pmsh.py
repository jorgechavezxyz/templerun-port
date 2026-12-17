"""Bake simple directional lighting into .pmsh vertex colours.

The converted meshes carry no normals and all vertex colours are white, so the
runner's unlit textured draw reads flat. This computes per-vertex normals from
the triangles (area-weighted) and writes a Lambert shade into the ABGR colour.

Usage: shade_pmsh.py SRC_DIR DST_DIR [--light x y z] [--ambient 0.45] [--diffuse 0.55]
Reads every .pmsh in SRC_DIR (the white originals) and writes the shaded copy to DST_DIR.
Layout (see mesh2psp.py): header 40 B, submesh 40 B each, 24-B vertices, u16 indices.
"""
import argparse, glob, os, struct
import numpy as np


def shade(path_in, path_out, light, ambient, diffuse):
    b = open(path_in, "rb").read()
    assert b[:4] == b"PMSH"
    ns, vc, ic = struct.unpack_from("<HII", b, 6)
    off = 40 + ns * 40
    raw = np.frombuffer(b, dtype=np.uint8, count=vc * 24, offset=off).reshape(vc, 24)
    u = raw[:, 0:8].view("<f4")                      # u, v
    col = raw[:, 8:12].view("<u4")[:, 0]              # ABGR
    pos = raw[:, 12:24].view("<f4").copy()            # x, y, z
    idx = np.frombuffer(b, dtype="<u2", count=ic, offset=off + vc * 24).astype(np.int64)
    tri = idx[: (ic // 3) * 3].reshape(-1, 3)

    # area-weighted vertex normals
    p0, p1, p2 = pos[tri[:, 0]], pos[tri[:, 1]], pos[tri[:, 2]]
    fn = np.cross(p1 - p0, p2 - p0)                   # length = 2 * area
    n = np.zeros((vc, 3), dtype=np.float64)
    for k in range(3):
        np.add.at(n, tri[:, k], fn)
    ln = np.linalg.norm(n, axis=1)
    ln[ln == 0] = 1.0
    n = n / ln[:, None]

    L = np.array(light, dtype=np.float64)
    L = L / np.linalg.norm(L)
    lam = np.clip(n @ L, 0.0, 1.0)
    shade_v = np.clip(ambient + diffuse * lam, 0.0, 1.0)

    # keep the original alpha, multiply RGB by the shade
    a = (col >> 24) & 0xFF
    r = (col & 0xFF) * shade_v
    g = ((col >> 8) & 0xFF) * shade_v
    bl = ((col >> 16) & 0xFF) * shade_v
    newcol = (a.astype(np.uint32) << 24) | (bl.astype(np.uint32) << 16) | (g.astype(np.uint32) << 8) | r.astype(np.uint32)

    out = bytearray(b)
    v = np.zeros((vc, 6), dtype="<f4")
    rec = np.zeros(vc, dtype=[("u", "<f4"), ("v", "<f4"), ("c", "<u4"), ("x", "<f4"), ("y", "<f4"), ("z", "<f4")])
    rec["u"], rec["v"], rec["c"] = u[:, 0], u[:, 1], newcol.astype(np.uint32)
    rec["x"], rec["y"], rec["z"] = pos[:, 0], pos[:, 1], pos[:, 2]
    out[off: off + vc * 24] = rec.tobytes()
    open(path_out, "wb").write(bytes(out))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("src")
    ap.add_argument("dst")
    ap.add_argument("--only", nargs="*", help="basenames to shade (default: all in dst that exist in src)")
    ap.add_argument("--light", nargs=3, type=float, default=[-0.35, 0.85, -0.45])
    ap.add_argument("--ambient", type=float, default=0.45)
    ap.add_argument("--diffuse", type=float, default=0.6)
    a = ap.parse_args()
    os.makedirs(a.dst, exist_ok=True)
    names = a.only or [os.path.basename(p) for p in glob.glob(os.path.join(a.dst, "*.pmsh"))]
    done = 0
    for nm in names:
        s = os.path.join(a.src, nm)
        if not os.path.exists(s):
            continue
        shade(s, os.path.join(a.dst, nm), a.light, a.ambient, a.diffuse)
        done += 1
    print("shaded", done, "meshes")


if __name__ == "__main__":
    main()
