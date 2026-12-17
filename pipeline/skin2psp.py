"""Unity SkinnedMeshRenderer + AnimationClips -> PSP skinned mesh (.pskn) and clips (.panm).

Reads the game data folder directly with UnityPy (the glTF export loses skinning).
Coordinates are mirrored on X (Unity is left-handed) to match the static-mesh pipeline.

.pskn (little endian):
  char[4] 'PSKN'; u16 version=1; u16 nbones; u32 nverts; u32 nidx; char tex[32]   (48 bytes)
  float mesh_from_root[16]                 row-major, constant (inverse of the renderer's rest transform)
  bone[nbones]: s16 parent; u16 pad; float rest_pos[3]; float rest_rot[4] (x,y,z,w); float rest_scale[3];
                float bind[16] (row-major inverse bind pose; identity for helper nodes); char name[32]  (140 bytes)
  vertex[nverts]: float u, v; float x, y, z; u8 bone[4]; float weight[4]      (40 bytes)
  u16 index[nidx]
.panm:
  char[4] 'PANM'; u16 nbones; u16 nframes; float fps; char name[32]
  frame[nframes] x bone[nbones]: float pos[3]; float rot[4]                  (28 bytes, local space)
Usage:
  skin2psp.py <data_dir> --list
  skin2psp.py <data_dir> <renderer_index> <out_dir> [--clips Run,Jump,...] [--fps 30] [--max 128]
"""
import argparse, os, struct, sys, io
import numpy as np
import UnityPy
from UnityPy.helpers.MeshHelper import MeshHandler

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tex2psp

S = np.diag([-1.0, 1.0, 1.0, 1.0])        # X mirror

def q_mirror(q):                            # mirror a rotation across the YZ plane
    x, y, z, w = q
    return (x, -y, -z, w)

def trs(p, q, s):
    x, y, z, w = q
    r = np.array([[1-2*(y*y+z*z), 2*(x*y-z*w), 2*(x*z+y*w)],
                  [2*(x*y+z*w), 1-2*(x*x+z*z), 2*(y*z-x*w)],
                  [2*(x*z-y*w), 2*(y*z+x*w), 1-2*(x*x+y*y)]])
    m = np.eye(4); m[:3, :3] = r * np.array(s)[None, :]; m[:3, 3] = p
    return m

def v3(v): return (v.x, v.y, v.z)
def q4(q): return (q.x, q.y, q.z, q.w)
def m44(m): return np.array([[getattr(m, f"e{r}{c}") for c in range(4)] for r in range(4)])

def name_of(t): return t.m_GameObject.read().m_Name

def transform_of(go):
    """The Transform component of a GameObject (UnityPy's helper breaks on Unity 3.x)."""
    for entry in go.m_Component:
        ptr = entry[1] if isinstance(entry, (tuple, list)) else getattr(entry, "component", entry)
        obj = ptr.read()
        if type(obj).__name__ == "Transform":
            return obj
    return None

def rig_clips(bone):
    """Clips listed on the rig's own Animation component (walking up from a bone), or None."""
    t = bone
    while t.m_Father and t.m_Father.path_id:
        t = t.m_Father.read(); go = t.m_GameObject.read()
        for entry in go.m_Component:
            ptr = entry[1] if isinstance(entry, (tuple, list)) else getattr(entry, "component", entry)
            try:
                obj = ptr.read()
            except Exception:          # some 3.x components don't parse; they're not needed
                continue
            if type(obj).__name__ == "Animation":
                return [c.read() for c in obj.m_Animations if c.path_id]
    return None

def top(t):
    while t.m_Father and t.m_Father.path_id: t = t.m_Father.read()
    return t

def list_renderers(env):
    out = []
    for o in env.objects:
        if o.type.name != "SkinnedMeshRenderer": continue
        d = o.read()
        if not d.m_Mesh or not d.m_Bones: continue
        out.append((d, name_of(top(d.m_Bones[0].read()))))
    return out

def export(data_dir, index, out_dir, clip_names=None, fps=30.0, tex_max=128, legacy_tex=False):
    env = UnityPy.load(data_dir)
    rends = list_renderers(env)
    smr, root_name = rends[index]
    mesh = smr.m_Mesh.read()
    h = MeshHandler(mesh); h.process()

    # ---- hierarchy: the skin bones plus every ancestor up to the top ----
    bones = [b.read() for b in smr.m_Bones]
    nodes, key = [], {}
    def add(t):
        k = t.object_reader.path_id
        if k in key: return key[k]
        parent = -1
        if t.m_Father and t.m_Father.path_id:
            parent = add(t.m_Father.read())
        key[k] = len(nodes); nodes.append((t, parent))
        return key[k]
    skin_idx = [add(b) for b in bones]
    smr_t = transform_of(smr.m_GameObject.read())
    smr_node = add(smr_t) if smr_t is not None else 0

    def world(i):
        t, p = nodes[i]
        m = trs(v3(t.m_LocalPosition), q4(t.m_LocalRotation), v3(t.m_LocalScale))
        return (world(p) @ m) if p >= 0 else m
    # Skinned vertices come out in the character's root (top node) space, which is upright.
    # (The renderer's own local space can be rotated, e.g. Z-up rigs from 3ds Max lie on their back.)
    mesh_from_root = np.eye(4)

    def full(i):                            # names from the top node down
        t, p = nodes[i]
        return (full(p) if p >= 0 else []) + [name_of(t)]

    bind = [np.eye(4) for _ in nodes]
    for bi, ni in enumerate(skin_idx):
        bind[ni] = S @ m44(mesh.m_BindPose[bi]) @ S

    # ---- vertices ----
    V = np.array(h.m_Vertices, np.float64).reshape(-1, 3) * [-1, 1, 1]
    UV = np.array(h.m_UV0, np.float64).reshape(-1, 2)
    W = np.array(h.m_BoneWeights, np.float64).reshape(-1, 4)
    BI = np.array(h.m_BoneIndices, np.int64).reshape(-1, 4)
    BI = np.array([[skin_idx[i] for i in row] for row in BI])
    W = W / np.maximum(W.sum(1, keepdims=True), 1e-8)
    tris = np.concatenate([np.array(t, np.int64).reshape(-1, 3) for t in h.get_triangles()])
    if len(V) > 65535 or len(nodes) > 255: raise ValueError("mesh too large")

    # ---- texture ----
    tex_name = ""
    try:
        mat = smr.m_Materials[0].read()
        t = dict((k.name if hasattr(k, "name") else k, v) for k, v in mat.m_SavedProperties.m_TexEnvs)["_MainTex"].m_Texture.read()
        tex_name = tex2psp_safe(t.m_Name)
        png = os.path.join(out_dir, tex_name + "_src.png")
        os.makedirs(out_dir, exist_ok=True)
        t.image.save(png)
        tex2psp.convert(png, os.path.join(out_dir, tex_name + ".ptex"), tex_max, legacy=legacy_tex)   # legacy: skin/ and monster/ predate the dithering quantizer
        os.remove(png)
    except Exception as e:
        print("texture skipped:", e)

    os.makedirs(out_dir, exist_ok=True)
    base = root_name.replace(" ", "_")
    with open(os.path.join(out_dir, base + ".pskn"), "wb") as f:
        f.write(b"PSKN" + struct.pack("<HHII32s", 1, len(nodes), len(V), tris.size, tex_name.encode()[:31]))
        f.write(struct.pack("<16f", *mesh_from_root.ravel()))
        for i, (t, p) in enumerate(nodes):
            lp = np.array(v3(t.m_LocalPosition)) * [-1, 1, 1]
            f.write(struct.pack("<hH3f4f3f16f32s", p, 0, *lp, *q_mirror(q4(t.m_LocalRotation)),
                                *v3(t.m_LocalScale), *bind[i].ravel(), name_of(t).encode()[:31]))
        for k in range(len(V)):
            f.write(struct.pack("<2f3f4B4f", UV[k, 0], 1.0 - UV[k, 1], *V[k], *BI[k].astype(np.uint8), *W[k]))
        f.write(tris.astype("<u2").tobytes())

    # ---- clips: sample curves at a fixed rate into local pos/rot per node ----
    # Clip paths are relative to whichever node holds the Animation component, which
    # isn't necessarily the top; try each depth and keep the one matching most curves.
    clips = rig_clips(bones[0])
    if not clips:                       # no Animation component: fall back to every clip in the data
        clips = [o.read() for o in env.objects if o.type.name == "AnimationClip"]
    # Some rigs (1.6.x characters) only list Run/Jump/Stumble on their Animation component; the slide clips are attached by
    # script. All characters share the Bip01 skeleton, so borrow the slide clip whose curve paths overlap this rig the most.
    have = {c.m_Name for c in clips}
    pool = [o.read() for o in env.objects if o.type.name == "AnimationClip"]
    rig_paths = {"/".join(full(i)[d:]) for i in range(len(nodes)) for d in range(1, 5) if len(full(i)) > d}
    for want in ("Slide Start", "Slide Loop"):
        if want in have: continue
        cands = [c for c in pool if c.m_Name == want]
        if cands:
            clips.append(max(cands, key=lambda c: len({cv.path for cv in c.m_RotationCurves} & rig_paths)))
    clips = [c for c in clips if not clip_names or c.m_Name in clip_names]
    all_paths = {cv.path for c in clips for cv in c.m_RotationCurves}
    fulls = [full(i) for i in range(len(nodes))]
    best = (-1, {})
    for depth in range(1, 5):
        cand = {"/".join(f[depth:]): i for i, f in enumerate(fulls) if len(f) > depth}
        score = len(all_paths & cand.keys())
        if score > best[0]: best = (score, cand)
    paths = best[1]
    written = []
    for c in clips:
        curves = {}
        for kind in ("m_PositionCurves", "m_RotationCurves"):
            for cv in getattr(c, kind):
                if cv.path in paths:
                    curves.setdefault(paths[cv.path], {})[kind] = cv.curve.m_Curve
        if len(curves) < len(bones) // 2: continue          # clip belongs to a different rig
        length = max(k.time for d in curves.values() for ks in d.values() for k in ks)
        nf = max(2, int(round(length * fps)) + 1)
        frames = np.zeros((nf, len(nodes), 7), np.float32)
        for i, (t, p) in enumerate(nodes):
            rest_p = np.array(v3(t.m_LocalPosition)); rest_q = np.array(q4(t.m_LocalRotation))
            for fi in range(nf):
                tm = fi / fps
                pos = sample(curves.get(i, {}).get("m_PositionCurves"), tm, rest_p, 3)
                rot = sample(curves.get(i, {}).get("m_RotationCurves"), tm, rest_q, 4)
                rot = rot / max(np.linalg.norm(rot), 1e-8)
                frames[fi, i, :3] = pos * [-1, 1, 1]
                frames[fi, i, 3:] = q_mirror(rot)
        n = 0; name = c.m_Name.replace(" ", "_")
        while os.path.exists(os.path.join(out_dir, f"{base}_{name}{'_%d' % n if n else ''}.panm")): n += 1
        fn = f"{base}_{name}{'_%d' % n if n else ''}.panm"
        with open(os.path.join(out_dir, fn), "wb") as f:
            f.write(b"PANM" + struct.pack("<HHf32s", len(nodes), nf, fps, c.m_Name.encode()[:31]))
            f.write(frames.astype("<f4").tobytes())
        written.append((fn, nf, len(curves)))
    return base, len(nodes), len(bones), len(V), len(tris), tex_name, written

def tex2psp_safe(s): return "".join(ch if ch.isalnum() or ch in "-_" else "_" for ch in s)[:31]

def sample(keys, t, rest, n):
    """Hermite-sample a Unity curve of n-component keyframes (value/inSlope/outSlope)."""
    if not keys: return np.array(rest, np.float64)
    vals = lambda k, a: np.array([getattr(getattr(k, a), c) for c in "xyzw"[:n]], np.float64)
    if t <= keys[0].time: return vals(keys[0], "value")
    if t >= keys[-1].time: return vals(keys[-1], "value")
    for a, b in zip(keys, keys[1:]):
        if a.time <= t <= b.time:
            dt = b.time - a.time
            if dt <= 0: return vals(b, "value")
            s = (t - a.time) / dt
            h00, h10, h01, h11 = 2*s**3-3*s**2+1, s**3-2*s**2+s, -2*s**3+3*s**2, s**3-s**2
            m0, m1 = vals(a, "outSlope"), vals(b, "inSlope")
            m0 = np.where(np.isfinite(m0), m0, 0); m1 = np.where(np.isfinite(m1), m1, 0)
            return h00 * vals(a, "value") + h10 * dt * m0 + h01 * vals(b, "value") + h11 * dt * m1

if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("data"); ap.add_argument("index", nargs="?"); ap.add_argument("out", nargs="?")
    ap.add_argument("--list", action="store_true"); ap.add_argument("--clips", default="")
    ap.add_argument("--fps", type=float, default=30.0); ap.add_argument("--max", type=int, default=128)
    ap.add_argument("--legacy-tex", action="store_true")
    a = ap.parse_args()
    if a.list:
        env = UnityPy.load(a.data)
        for i, (d, root) in enumerate(list_renderers(env)):
            print(i, root, d.m_Mesh.read().m_Name, len(d.m_Bones), "bones")
    else:
        print(export(a.data, int(a.index), a.out, [c for c in a.clips.split(",") if c] or None, a.fps, a.max, a.legacy_tex))
