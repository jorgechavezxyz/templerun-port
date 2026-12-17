"""Rebuild the lit temple meshes from the raw Unity mesh assets.

The AssetRipper .glb export of these Unity 3.x meshes (channels vertex, normal, uv0, uv1, tangent; stride 56; index buffer
stored as a triangle strip) put the raw uv1 (lightmap UVs) into TEXCOORD_0 and unusable data into TEXCOORD_1, and merged
vertices that differ only in uv0. Neither set can be recovered from the .glb, so each lit .glb primitive is replaced by the
raw submesh with the same vertex positions (ExportedProject/Assets/Mesh/*.asset, YAML with _typelessdata/m_IndexBuffer).
The .glb still supplies the node transforms and the materials.

source(prefab_name) -> function(glb_pos[n,3], glb_tris[m,3]) -> (pos, uv0, uv1, tris) or None
  pos in .glb space (raw x mirrored), UVs in glTF convention (v down), tris wound like the .glb triangles.
"""
import glob, os, re
import numpy as np

RAW = os.environ.get("TR_PROJECT_ASSETS", r"C:/Users/Jorge Chavez/Desktop/TempleRunPSP_backup_2026-12-15/scratch_exports/tr-1.0.8/ExportedProject/Assets")   # AssetRipper Unity-project export /Assets (the build tool sets it)
VT = np.dtype([("p", "<f4", 3), ("n", "<f4", 3), ("uv", "<f4", 2), ("uv1", "<f4", 2), ("t", "<f4", 4)])
_guid = None

def _guids():
    global _guid
    if _guid is None:
        _guid = {}
        for m in glob.glob(os.path.join(RAW, "Mesh", "*.asset.meta")):
            g = re.search(r"guid: ([0-9a-f]+)", open(m).read())
            if g: _guid[g.group(1)] = m[:-5]
    return _guid

def raw_mesh(path):
    """-> (vertices, [triangle arrays per submesh]) or None."""
    s = open(path).read()
    if int(re.search(r"m_CurrentChannels: (\d+)", s).group(1)) != 59: return None
    V = np.frombuffer(bytes.fromhex(re.search(r"_typelessdata: ([0-9a-f]*)", s).group(1)), VT)
    ib = np.frombuffer(bytes.fromhex(re.search(r"m_IndexBuffer: ([0-9a-f]*)", s).group(1)), "<u2").astype(np.int64)
    subs = []
    for fb, cnt, strip in re.findall(r"firstByte: (\d+)\s+indexCount: (\d+)\s+isTriStrip: (\d+)", s):
        idx = ib[int(fb) // 2: int(fb) // 2 + int(cnt)]
        if strip != "0":
            t = [(a, b, c) if i % 2 == 0 else (b, a, c) for i, (a, b, c) in enumerate(zip(idx, idx[1:], idx[2:]))]
            t = np.array([x for x in t if x[0] != x[1] and x[1] != x[2] and x[0] != x[2]], np.int64).reshape(-1, 3)
        else:
            t = idx.reshape(-1, 3)
        subs.append(t)
    return V, subs

def _key(p):
    return [tuple(x) for x in np.round(np.asarray(p, np.float64), 2).tolist()]

def source(prefab_name):
    pf = glob.glob(os.path.join(RAW, "Resources", "**", prefab_name + ".prefab"), recursive=True)
    if not pf: return None
    raws = [raw_mesh(_guids()[g]) for g in re.findall(r"m_Mesh: \{fileID: \d+, guid: ([0-9a-f]+)", open(pf[0]).read()) if g in _guids()]
    cands = []                                                    # (position-key set, V, tris)
    for r in raws:
        if r is None: continue
        V, subs = r
        P = V["p"].astype(np.float64) * [-1, 1, 1]
        keys = _key(P)
        for t in subs:
            if len(t): cands.append(({keys[i] for i in np.unique(t)}, V, P, t))
    if not cands: return None

    def fix(glb_pos, glb_tris):
        gk = _key(glb_pos); gset = set(gk)
        best = max(cands, key=lambda c: len(c[0] & gset) / len(c[0] | gset))
        cset, V, P, t = best
        if len(cset & gset) / len(cset | gset) < 0.95: return None
        used = np.unique(t); remap = -np.ones(len(V), np.int64); remap[used] = np.arange(len(used))
        tris = remap[t]
        # winding: the x mirror flips it; vote against the .glb triangles (cyclic, by position)
        def cyc(a, b, c): m = min(a, b, c); return (a, b, c) if m == a else (b, c, a) if m == b else (c, a, b)
        gt = {cyc(*(gk[i] for i in tr)) for tr in glb_tris.tolist()}
        pk = _key(P[used])
        same = sum(cyc(pk[a], pk[b], pk[c]) in gt for a, b, c in tris.tolist())
        flip = sum(cyc(pk[a], pk[c], pk[b]) in gt for a, b, c in tris.tolist())
        if flip > same: tris = tris[:, [0, 2, 1]]
        uv0 = np.c_[V["uv"][used, 0], 1 - V["uv"][used, 1]].astype(np.float32)
        uv1 = np.c_[V["uv1"][used, 0], 1 - V["uv1"][used, 1]].astype(np.float32)
        return P[used], uv0, uv1, tris
    return fix
