"""Split long triangle edges in .pmsh meshes so the PSP's GE never drops a large triangle near the camera.

Real PSP hardware rejects a whole triangle once a vertex projects outside its ~4096 px guard band, which happens to long
tree trunks, arches and cliff faces passing beside or under the camera (PPSSPP mostly hides this). Every edge longer than
--max units is cut at its midpoint, the same way in every triangle that shares it (midpoints are cached per edge), so no
T-junction cracks appear. UVs, lightmap UVs and vertex colours are interpolated; bounds are unchanged.

Usage: subdiv_pmsh.py <src mesh dir (originals)> <out mesh dir> [--max 30] [--float (write v2 float vertices, not packed v3)]
The originals are kept in the source dir and never modified, so the tool can be re-run with another limit.
"""
import glob, math, os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pmsh_pack

def lerp_vert(a, b):
    u = (a[0] + b[0]) / 2; v = (a[1] + b[1]) / 2
    ca = [(a[2] >> s) & 255 for s in (0, 8, 16, 24)]; cb = [(b[2] >> s) & 255 for s in (0, 8, 16, 24)]
    c = 0
    for i, s in enumerate((0, 8, 16, 24)): c |= ((ca[i] + cb[i] + 1) // 2) << s
    return (u, v, c, (a[3] + b[3]) / 2, (a[4] + b[4]) / 2, (a[5] + b[5]) / 2)

def process(src, dst, lim):
    b = open(src, "rb").read()
    ver, nsub = struct.unpack_from("<HH", b, 4)
    nv, ni = struct.unpack_from("<II", b, 8)
    bounds = b[16:40]
    subs = [struct.unpack_from("<32sII", b, 40 + i * 40) for i in range(nsub)]
    vo = 40 + nsub * 40
    V = [list(struct.unpack_from("<ffIfff", b, vo + i * 24)) for i in range(nv)]
    io = vo + nv * 24
    I = list(struct.unpack_from("<%dH" % ni, b, io))
    L = None
    if ver >= 2:
        lo = (io + ni * 2 + 3) & ~3
        if lo + nv * 24 <= len(b): L = [list(struct.unpack_from("<ffIfff", b, lo + i * 24)) for i in range(nv)]
    def length(i, j):
        p, q = V[i], V[j]; return math.dist(p[3:6], q[3:6])
    newsubs, newidx = [], []
    for name, start, count in subs:
        tris = [tuple(I[start + k:start + k + 3]) for k in range(0, count - count % 3, 3)]
        mid = {}
        def midpoint(i, j):
            key = (min(i, j), max(i, j))
            if key not in mid:
                V.append(list(lerp_vert(V[i], V[j])))
                if L is not None: L.append(list(lerp_vert(L[i], L[j])))
                mid[key] = len(V) - 1
            return mid[key]
        for _ in range(8):                                     # each pass halves the long edges
            out, changed = [], False
            for a, bb, c in tris:
                la, lb, lc = length(a, bb) > lim, length(bb, c) > lim, length(c, a) > lim
                n = la + lb + lc
                if n == 0: out.append((a, bb, c)); continue
                changed = True
                if n == 3:
                    ab, bc, ca = midpoint(a, bb), midpoint(bb, c), midpoint(c, a)
                    out += [(a, ab, ca), (ab, bb, bc), (ca, bc, c), (ab, bc, ca)]
                    continue
                # rotate so the split edges come first: one long edge = (a, b); two = (a, b) and (b, c)
                t = (a, bb, c); f = (la, lb, lc)
                for r in range(3):
                    if (n == 1 and f[0]) or (n == 2 and f[0] and f[1]): break
                    t = t[1:] + t[:1]; f = f[1:] + f[:1]
                a2, b2, c2 = t
                if n == 1:
                    m = midpoint(a2, b2); out += [(a2, m, c2), (m, b2, c2)]
                else:
                    m1, m2 = midpoint(a2, b2), midpoint(b2, c2); out += [(a2, m1, c2), (m1, b2, m2), (m1, m2, c2)]
            tris = out
            if not changed: break
        newsubs.append((name, len(newidx), len(tris) * 3))
        for t in tris: newidx += t
    if len(V) > 65535: raise SystemExit("%s: too many vertices (%d)" % (src, len(V)))
    o = bytearray(b[:4]) + struct.pack("<HHII", ver, nsub, len(V), len(newidx)) + bounds
    for name, start, count in newsubs: o += struct.pack("<32sII", name, start, count)
    for v in V: o += struct.pack("<ffIfff", *v)
    o += struct.pack("<%dH" % len(newidx), *newidx)
    if L is not None:
        while len(o) % 4: o += b"\0"
        for v in L: o += struct.pack("<ffIfff", *v)
    p = None if "--float" in sys.argv else pmsh_pack.pack(bytes(o))   # PMSH v3: the GE-ready 16-bit vertices (see pmsh_pack.py)
    open(dst, "wb").write(p if p is not None else o)
    return nv, len(V), ni // 3, len(newidx) // 3

def main():
    src, dst = sys.argv[1], sys.argv[2]
    lim = float(sys.argv[sys.argv.index("--max") + 1]) if "--max" in sys.argv else 30.0
    tv0 = tv1 = 0
    for f in sorted(glob.glob(os.path.join(src, "*.pmsh"))):
        nv0, nv1, nt0, nt1 = process(f, os.path.join(dst, os.path.basename(f)), lim)
        tv0 += nv0; tv1 += nv1
        if nt1 != nt0: print("%-48s tris %5d -> %5d" % (os.path.basename(f), nt0, nt1))
    print("vertices %d -> %d" % (tv0, tv1))

if __name__ == "__main__":
    main()
