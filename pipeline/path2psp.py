"""Unity path-piece prefabs -> pathdata.c for the PSP runner.

Reads the AssetRipper Unity project and, for each Temple-level path piece, pulls out the Region2D
polygons (ground / obstacle) in the piece's own XZ plane, with the Obstacle flags that sit on the
same GameObject (MustJumpOver, MustSlideUnder, DoesKill) and the Region2D.Height used for jump clearance.
Coordinates stay in Unity space (x east, z north, left-handed); the runner mirrors x only when drawing.
Mesh files are named after the prefab: <prefab>_prefab.pmsh (already converted by convert_all.py).

Usage: path2psp.py <ExportedProject/Assets/Resources/prefabs/temple/walls> <out pathdata.c>
"""
import math, os, re, sys

PIECES = """
templeStraightVert templeStraightVert2 templeStraightVert3 templeStraightVert4 templeStraightVert5 templeStraightTowerVert
templeStraightHorz templeStraightHorz2 templeStraightHorz3 templeStraightHorz4 templeStraightHorz5 templeStraightTowerHorz
templeTurnA templeTurnB templeTurnC templeTurnD templeTLeft templeTRight templeTUp templeTDown
templeStraightHoleVert templeStraightHoleLongAVert templeStraightHoleLongBVert
templeStraightHoleHorz templeStraightHoleLongAHorz templeStraightHoleLongBHorz
templeStraightNarrowSmallLeftVert templeStraightNarrowSmallRightVert templeStraightNarrowSmallDownHorz templeStraightNarrowSmallUpHorz
templeStraightNarrowLongLeftVert templeStraightNarrowLongLeftAVert templeStraightNarrowLongLeftBVert
templeStraightNarrowLongRightVert templeStraightNarrowLongRightAVert templeStraightNarrowLongRightBVert
templeStraightNarrowLongUpHorz templeStraightNarrowLongUpAHorz templeStraightNarrowLongUpBHorz
templeStraightNarrowLongDownHorz templeStraightNarrowLongDownAHorz templeStraightNarrowLongDownBHorz
templeStraightFlameTowerHighVert templeStraightFlameTowerHighHorz
templeStraightTreeTripLeftVert templeStraightTreeTripRightVert templeStraightTreeTripDownHorz templeStraightTreeTripUpHorz
templeStraightTreeJumpLeftVert templeStraightTreeJumpRightVert templeStraightTreeJumpDownHorz templeStraightTreeJumpUpHorz
templeStraightTreeSlideVert templeStraightTreeSlideHorz
temple
plankStraightVert plankStraightHorz plankStraightTowerVert plankStraightTowerHorz plankStraightHoleVert plankStraightHoleHorz
plankTurnA plankTurnB plankTurnC plankTurnD plankTLeft plankTRight plankTUp plankTDown
cliffStraightVert cliffStraightHorz cliffStraightTreeVert cliffStraightTreeHorz
cliffTurnA cliffTurnB cliffTurnC cliffTurnD cliffTLeft cliffTRight cliffTUp cliffTDown
templeToPlankCapAVert templeToPlankCapBVert templeToPlankCapAHorz templeToPlankCapBHorz
cliffToTempleCapAVert cliffToTempleCapBVert cliffToTempleCapAHorz cliffToTempleCapBHorz
""".split()

def fid(s):
    m = re.search(r"fileID:\s*(-?\d+)", s)
    return int(m.group(1)) if m else 0

def vec(body, key, n):
    m = re.search(key + r":\s*\{([^}]*)\}", body)
    if not m: return None
    d = dict(kv.split(":") for kv in m.group(1).replace(" ", "").split(","))
    return [float(d[k]) for k in "xyzw"[:n]]

def matmul(a, b):
    return [[sum(a[i][k] * b[k][j] for k in range(4)) for j in range(4)] for i in range(4)]

def trs(p, q, s):
    x, y, z, w = q
    r = [[1 - 2*(y*y+z*z), 2*(x*y - z*w), 2*(x*z + y*w)],
         [2*(x*y + z*w), 1 - 2*(x*x+z*z), 2*(y*z - x*w)],
         [2*(x*z - y*w), 2*(y*z + x*w), 1 - 2*(x*x+y*y)]]
    m = [[r[i][j] * s[j] for j in range(3)] + [p[i]] for i in range(3)]
    return m + [[0, 0, 0, 1]]

def parse(path):
    text = open(path, encoding="utf8").read()
    parts = re.split(r"^--- !u!(\d+) &(-?\d+)\s*$", text, flags=re.M)
    docs = {}
    for i in range(1, len(parts), 3):
        docs[int(parts[i + 1])] = (int(parts[i]), parts[i + 2])
    tr, go_of_tr, comps = {}, {}, []
    for f, (cid, body) in docs.items():
        if cid == 4:
            go = fid(re.search(r"m_GameObject:.*", body).group(0))
            father = fid(re.search(r"m_Father:.*", body).group(0))
            tr[f] = dict(go=go, father=father, p=vec(body, "m_LocalPosition", 3), q=vec(body, "m_LocalRotation", 4),
                         s=vec(body, "m_LocalScale", 3))
            go_of_tr[go] = f
        elif cid == 114:
            go = fid(re.search(r"m_GameObject:.*", body).group(0))
            comps.append((go, body))
    def world(tf):
        t = tr[tf]
        m = trs(t["p"], t["q"], t["s"])
        if t["father"] == 0 or t["father"] not in tr:
            return None                      # the prefab root itself is treated as identity
        up = world(t["father"])
        return m if up is None else matmul(up, m)
    obst = {}
    for go, body in comps:
        if "MustJumpOver" in body:
            g = lambda k: int(re.search(k + r":\s*(\d)", body).group(1))
            obst[go] = dict(jump=g("MustJumpOver"), slide=g("MustSlideUnder"), kill=g("DoesKill"))
    regions = []
    for go, body in comps:
        if "Points:" not in body: continue
        pts = [(float(a), float(b)) for a, b in re.findall(r"- \{x:\s*(-?[\d.E+-]+),\s*y:\s*(-?[\d.E+-]+)\}", body.split("Points:")[1].split("TestPoint")[0])]
        h = float(re.search(r"Height:\s*(-?[\d.E+-]+)", body).group(1))
        m = world(go_of_tr[go])
        if m is None: m = trs([0, 0, 0], [0, 0, 0, 1], [1, 1, 1])
        wp = [(m[0][0]*x + m[0][2]*z + m[0][3], m[2][0]*x + m[2][2]*z + m[2][3]) for x, z in pts]
        o = obst.get(go)
        regions.append(dict(pts=wp, h=h, obst=o))
    return regions

def main(wall_dir, out):
    lines = ["/* generated by pipeline/path2psp.py from the Unity path prefabs: do not edit */",
             '#include "pathdata.h"', ""]
    table = []
    for name in PIECES:
        p = os.path.join(wall_dir, name + "_prefab.prefab")
        if name == "temple": p = os.path.join(wall_dir, "..", "temple", "temple_prefab.prefab")   # start piece
        if not os.path.exists(p):
            print("missing", name); continue
        regs = parse(p)
        for i, r in enumerate(regs):
            c = ", ".join("%.3ff, %.3ff" % q for q in r["pts"])
            lines.append("static const float %s_p%d[] = { %s };" % (name, i, c))
        lines.append("static const PathRegion %s_r[] = {" % name)
        for i, r in enumerate(regs):
            o = r["obst"]
            lines.append("    { %d, %s_p%d, %.3ff, %d, %d, %d, %d }," % (
                len(r["pts"]), name, i, r["h"], 1 if o else 0, o["jump"] if o else 0, o["slide"] if o else 0, o["kill"] if o else 0))
        if not regs: lines.append("    { 0, 0, 0, 0, 0, 0, 0 },")
        lines.append("};")
        table.append((name, len(regs)))
        print("%-42s regions=%d %s" % (name, len(regs), [(len(r['pts']), r['h'], r['obst']) for r in regs if r['obst']]))
    lines.append("")
    lines.append("const PathPiece path_pieces[] = {")
    for n, k in table:
        lines.append('    { "%s", %d, %s_r },' % (n, k, n))
    lines.append("};")
    lines.append("const int path_piece_count = %d;" % len(table))
    open(out, "w").write("\n".join(lines) + "\n")

if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
