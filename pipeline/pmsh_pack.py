"""PMSH v2 (float vertices) -> PMSH v3 (the packed 16-bit vertices res_mesh used to build at every load).

The packing repeats engine/res.c mesh_pack step by step in float32 (round half to even, like lrintf), so the result is
bit-identical to what the game built in memory (checked on the PSP side with the packcheck.txt test hook). Meshes with a
position off the +-256 grid stay v2, as mesh_pack leaves them as floats.

v3 layout (little endian, every array 16-byte aligned for the GE):
  0  char[4] 'PMSH'; u16 version = 3; u16 nsub; u32 nvert; u32 nidx; f32 bmin[3]; f32 bmax[3]
  40 u32 flags (1 = lightmap vertices present); f32 uvk[4]; f32 lmk[4]          (76 bytes)
  76 Submesh[nsub] (char tex[32]; u32 start, count)
  then, each aligned to 16: u16 idx[nidx]; PVert[nvert] (u16 u, v; u32 color; s16 x, y, z, pad); PLVert[nvert] (u16 u, v; s16 x, y, z)
Usage: pmsh_pack.py in.pmsh out.pmsh   |   pmsh_pack.py --dir src_dir dst_dir
"""
import os, struct, sys
import numpy as np
F = np.float32
VDT = np.dtype([("u", "<f4"), ("v", "<f4"), ("color", "<u4"), ("x", "<f4"), ("y", "<f4"), ("z", "<f4")])

def al16(n): return (n + 15) & ~15

def pack(d):
    if d[:4] != b"PMSH": return None
    ver, nsub, nvert, nidx = struct.unpack_from("<HHII", d, 4)
    if ver >= 3: return None
    o = 40 + nsub * 40
    v = np.frombuffer(d, VDT, nvert, o); o += nvert * 24
    idx = d[o:o + nidx * 2]; o += nidx * 2
    l = None
    if ver >= 2:
        o = (o + 3) & ~3
        if o + nvert * 24 <= len(d): l = np.frombuffer(d, VDT, nvert, o)
    for a in "xyz":
        if np.any(np.abs(v[a]) >= F(255.9)): return None          # mesh_pack keeps it as floats
    k = np.zeros((2, 4), F)
    for s in range(2):
        p = (l if s else v) if (s == 0 or l is not None) else None
        for ai, a in enumerate("uv"):
            lo = F(np.min(p[a])) if p is not None and nvert else F(1e30)
            hi = F(np.max(p[a])) if p is not None and nvert else F(-1e30)
            if p is not None and nvert:                            # mesh_pack's running min/max starts at +-1e30
                lo = min(lo, F(1e30)); hi = max(hi, F(-1e30))
            r = F(F(hi - lo) * F(0.5))
            if not (r > F(1e-6)): r = F(1.0)
            k[s][ai] = F(r * F(65536.0 / 65535.0))
            k[s][2 + ai] = lo if lo < F(1e29) else F(0.0)
    def pk_uv(f, lo, kk):
        q = F(F(F(f - lo) / kk) * F(32768.0))
        q = np.where(q < 0, F(0), np.where(q > F(65535.0), F(65535.0), q))
        return np.rint(q).astype("<u2")
    def pk_pos(f): return np.rint(F(f * F(32768.0 / 256.0))).astype("<i2")
    pv = np.zeros(nvert, np.dtype([("u", "<u2"), ("v", "<u2"), ("color", "<u4"), ("x", "<i2"), ("y", "<i2"), ("z", "<i2"), ("pad", "<i2")]))
    pv["u"] = pk_uv(v["u"], k[0][2], k[0][0]); pv["v"] = pk_uv(v["v"], k[0][3], k[0][1]); pv["color"] = v["color"]
    pv["x"] = pk_pos(v["x"]); pv["y"] = pk_pos(v["y"]); pv["z"] = pk_pos(v["z"])
    plv = b""
    if l is not None:
        q = np.zeros(nvert, np.dtype([("u", "<u2"), ("v", "<u2"), ("x", "<i2"), ("y", "<i2"), ("z", "<i2")]))
        q["u"] = pk_uv(l["u"], k[1][2], k[1][0]); q["v"] = pk_uv(l["v"], k[1][3], k[1][1])
        q["x"] = pv["x"]; q["y"] = pv["y"]; q["z"] = pv["z"]
        plv = q.tobytes()
    head = b"PMSH" + struct.pack("<HHII", 3, nsub, nvert, nidx) + d[16:40]
    head += struct.pack("<I", 1 if l is not None else 0) + k[0].astype("<f4").tobytes() + k[1].astype("<f4").tobytes()
    head += d[40:40 + nsub * 40]
    out = bytearray(head); out += b"\0" * (al16(len(out)) - len(out))
    out += idx; out += b"\0" * (al16(len(out)) - len(out))
    out += pv.tobytes(); out += plv; out += b"\0" * (al16(len(out)) - len(out))
    return bytes(out)

def run_file(src, dst):
    d = open(src, "rb").read(); p = pack(d)
    open(dst, "wb").write(p if p is not None else d)
    return len(d), len(p if p is not None else d), p is not None

if __name__ == "__main__":
    if sys.argv[1] == "--dir":
        a, b = sys.argv[2], sys.argv[3]; os.makedirs(b, exist_ok=True); t0 = t1 = n = kept = 0
        for f in sorted(os.listdir(a)):
            if not f.endswith(".pmsh"): continue
            s0, s1, ok = run_file(os.path.join(a, f), os.path.join(b, f)); t0 += s0; t1 += s1; n += 1; kept += not ok
        print(f"{n} meshes ({kept} kept as v2): {t0 // 1024} KB -> {t1 // 1024} KB")
    else:
        print(run_file(sys.argv[1], sys.argv[2]))
