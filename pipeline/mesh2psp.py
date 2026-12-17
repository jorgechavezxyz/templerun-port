"""glTF/GLB -> PSP mesh (.pmsh) for sceGuDrawArray.

Vertex format (24 bytes, GU order texture/color/position):
  GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_INDEX_16BIT
  float u, v; u32 color (ABGR); float x, y, z
File layout (little endian):
  char[4] 'PMSH'; u16 version=1; u16 submesh_count
  u32 vertex_count; u32 index_count
  float bbox_min[3], bbox_max[3]
  submesh[submesh_count]: char tex[32] (texture basename, no ext); u32 index_start; u32 index_count
  vertex[vertex_count]; u16 index[index_count]  (triangle list)
Meshes over 65535 vertices are rejected (split in Blender first).
Usage: mesh2psp.py in.glb out.pmsh [--scale 1.0]
"""
import argparse, os, struct
import numpy as np
from pygltflib import GLTF2

COMP = {5120: np.int8, 5121: np.uint8, 5122: np.int16, 5123: np.uint16, 5125: np.uint32, 5126: np.float32}
NCOMP = {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4}

def read_accessor(g, blob, i):
    acc = g.accessors[i]; bv = g.bufferViews[acc.bufferView]
    dt = np.dtype(COMP[acc.componentType]); n = NCOMP[acc.type]
    start = (bv.byteOffset or 0) + (acc.byteOffset or 0)
    stride = bv.byteStride or dt.itemsize * n
    raw = np.frombuffer(blob, np.uint8, acc.count * stride, start) if stride else None
    arr = np.lib.stride_tricks.as_strided(np.frombuffer(blob, dt, offset=start), (acc.count, n), (stride, dt.itemsize)).copy() \
        if stride != dt.itemsize * n else np.frombuffer(blob, dt, acc.count * n, start).reshape(acc.count, n).copy()
    if acc.normalized and dt.kind in "iu":
        arr = arr.astype(np.float32) / np.iinfo(dt).max
    return arr

def _safe(s):
    return "".join(ch if ch.isalnum() or ch in "-_" else "_" for ch in s).strip("_")[:31]

def _image_index(g, prim):
    try:
        t = g.materials[prim.material].pbrMetallicRoughness.baseColorTexture
        return g.textures[t.index].source
    except Exception:
        return None

def tex_name(g, prim):
    """Texture name: linked file name, else image name, else material name."""
    i = _image_index(g, prim)
    if i is None:
        return ""
    img = g.images[i]
    if img.uri and not img.uri.startswith("data:"):
        return _safe(os.path.splitext(os.path.basename(img.uri))[0])
    if img.name:
        return _safe(img.name)
    m = g.materials[prim.material]
    return _safe(m.name or f"img{i}")

def embedded_images(src):
    """Return {texture_name: png_bytes} for images stored inside a GLB."""
    g = GLTF2().load(src); blob = g.binary_blob(); out = {}
    for mesh in g.meshes:
        for p in mesh.primitives:
            i = _image_index(g, p)
            if i is None or g.images[i].bufferView is None:
                continue
            bv = g.bufferViews[g.images[i].bufferView]
            off = bv.byteOffset or 0
            out[tex_name(g, p)] = blob[off: off + bv.byteLength]
    return out

def _node_matrix(n):
    if n.matrix:
        return np.array(n.matrix, np.float64).reshape(4, 4).T  # glTF is column-major
    t = np.eye(4); r = np.eye(4); s = np.eye(4)
    if n.translation: t[:3, 3] = n.translation
    if n.rotation:
        x, y, z, w = n.rotation
        r[:3, :3] = [[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
                     [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                     [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]]
    if n.scale: s[0, 0], s[1, 1], s[2, 2] = n.scale
    return t @ r @ s

def mesh_instances(g):
    """Yield (mesh_index, world_matrix) for every node in the default scene."""
    roots = g.scenes[g.scene or 0].nodes if g.scenes else range(len(g.nodes))
    stack = [(i, np.eye(4)) for i in roots]
    seen = False
    while stack:
        i, parent = stack.pop()
        n = g.nodes[i]; m = parent @ _node_matrix(n)
        if n.mesh is not None:
            seen = True; yield n.mesh, m
        stack.extend((c, m) for c in (n.children or []))
    if not seen:  # no scene graph: meshes as-is
        for i in range(len(g.meshes)):
            yield i, np.eye(4)

def sample_lightmap(lm, uv, gain=1.0):
    """Bilinear lightmap sample at wrapped UVs (the original shader multiplies the albedo by _Lightmap on UV1).
    lm: float32 HxWx3 in 0..255. Returns n x 3 uint32 channels."""
    H, W, _ = lm.shape
    u = np.mod(uv[:, 0], 1.0) * (W - 1); v = np.mod(uv[:, 1], 1.0) * (H - 1)
    x0 = np.floor(u).astype(int); y0 = np.floor(v).astype(int)
    x1 = np.minimum(x0 + 1, W - 1); y1 = np.minimum(y0 + 1, H - 1)
    fx = (u - x0)[:, None]; fy = (v - y0)[:, None]
    c = lm[y0, x0] * (1 - fx) * (1 - fy) + lm[y0, x1] * fx * (1 - fy) + lm[y1, x0] * (1 - fx) * fy + lm[y1, x1] * fx * fy
    return np.clip(c * gain, 0, 255).astype(np.uint32)

def convert(src, dst, scale=1.0, recenter=True, lightmap=None, lm_gain=1.0, lm_uv=False, uv_fix=None):
    """lm_uv: keep the lightmap UV set (TEXCOORD_1) for a per-pixel second pass. Writes PMSH version 2: after the indices
    (padded to 4 bytes) a second vertex array of the same layout whose u,v are the lightmap UVs (colour white). Lit
    primitives then get white vertex colours, since the original shader ignores vertex colours.
    uv_fix: unity_uv.source(name); replaces lit primitives with the raw Unity submesh (the .glb mislabels the UV sets)."""
    g = GLTF2().load(src); blob = g.binary_blob()
    verts, idxs, subs, uv1s = [], [], [], []
    any_uv1 = False
    base = 0
    for mi, world in mesh_instances(g):
        mesh = g.meshes[mi]
        for p in mesh.primitives:
            if p.mode not in (None, 4):  # triangles only
                continue
            pos = read_accessor(g, blob, p.attributes.POSITION).astype(np.float64)
            n = len(pos)
            uv = read_accessor(g, blob, p.attributes.TEXCOORD_0) if p.attributes.TEXCOORD_0 is not None else np.zeros((n, 2), np.float32)
            has1 = getattr(p.attributes, "TEXCOORD_1", None) is not None
            raw_ind = None
            if uv_fix is not None and has1:
                gi = read_accessor(g, blob, p.indices).reshape(-1, 3) if p.indices is not None else np.arange(n).reshape(-1, 3)
                r = uv_fix(pos, gi)
                if r is None:
                    print(f"  raw mesh not found for a primitive of {os.path.basename(src)}; kept the .glb data")
                else:
                    pos, uv, fixed1, raw_ind = r; n = len(pos)
            pos = (np.c_[pos, np.ones(len(pos))] @ world.T)[:, :3] * scale
            if raw_ind is not None:
                uv1s.append(fixed1 if lm_uv else np.zeros((n, 2), np.float32))
            else:
                uv1s.append(read_accessor(g, blob, p.attributes.TEXCOORD_1).astype(np.float32) if (lm_uv and has1) else np.zeros((n, 2), np.float32))
            if lm_uv and has1:
                any_uv1 = True
                c = np.full((n, 4), 255, np.uint32)
            elif p.attributes.COLOR_0 is not None:
                c = read_accessor(g, blob, p.attributes.COLOR_0)
                c = np.clip(c if c.dtype == np.float32 else c / 255.0, 0, 1)
                if c.shape[1] == 3: c = np.hstack([c, np.ones((n, 1))])
                c = (c * 255).astype(np.uint32)
            elif lightmap is not None and getattr(p.attributes, "TEXCOORD_1", None) is not None:
                uv1 = read_accessor(g, blob, p.attributes.TEXCOORD_1).astype(np.float64)
                c = np.hstack([sample_lightmap(lightmap, uv1, lm_gain), np.full((n, 1), 255, np.uint32)])
            else:
                c = np.full((n, 4), 255, np.uint32)
            col = (c[:, 3] << 24) | (c[:, 2] << 16) | (c[:, 1] << 8) | c[:, 0]
            ind = raw_ind.ravel() if raw_ind is not None else read_accessor(g, blob, p.indices).ravel() if p.indices is not None else np.arange(n)
            v = np.zeros(n, dtype=[("u", "<f4"), ("v", "<f4"), ("c", "<u4"), ("p", "<f4", 3)])
            v["u"], v["v"], v["c"], v["p"] = uv[:, 0], uv[:, 1], col, pos
            subs.append((tex_name(g, p), sum(len(i) for i in idxs), len(ind)))
            verts.append(v); idxs.append(ind.astype(np.int64) + base); base += n
    if not verts:
        raise ValueError("no triangle primitives")
    V = np.concatenate(verts); I = np.concatenate(idxs)
    if len(V) > 65535:
        raise ValueError(f"{len(V)} vertices > 65535; split the mesh")
    lo, hi = V["p"].min(0), V["p"].max(0)
    with open(dst, "wb") as f:
        f.write(b"PMSH" + struct.pack("<HHII", 2 if any_uv1 else 1, len(subs), len(V), len(I)))
        f.write(struct.pack("<6f", *lo, *hi))
        for name, s, cnt in subs:
            f.write(struct.pack("<32sII", name.encode()[:31], s, cnt))
        f.write(V.tobytes()); f.write(I.astype("<u2").tobytes())
        if any_uv1:
            if (len(I) * 2) % 4: f.write(b"\0\0")
            L = V.copy(); U1 = np.concatenate(uv1s)
            L["u"], L["v"], L["c"] = U1[:, 0], U1[:, 1], 0xffffffff
            f.write(L.tobytes())
    return len(V), len(I) // 3, len(subs)

def read(path):
    b = open(path, "rb").read(); assert b[:4] == b"PMSH"
    ver, ns, nv, ni = struct.unpack_from("<HHII", b, 4)
    return dict(submeshes=ns, vertices=nv, triangles=ni // 3, bbox=struct.unpack_from("<6f", b, 16), size=len(b))

if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("src"); ap.add_argument("dst"); ap.add_argument("--scale", type=float, default=1.0)
    a = ap.parse_args()
    print(convert(a.src, a.dst, a.scale))
