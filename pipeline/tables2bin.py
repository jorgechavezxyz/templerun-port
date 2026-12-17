"""Game tables -> data/tables.bin for the runner (loaded by psp/runner/tables.c): death screens (death2psp), objectives
(objectives2psp, with the extra 1.6.x entries) and path-piece regions (path2psp). Same data and rounding as the C tables
those scripts used to generate, so the game behaves the same; only the container changed (the EBOOT now holds no data).
Usage: tables2bin.py <dir with ImageData.txt + Strings.txt> <1.0.8 RecordManager.cs> <1.6.x RecordManager.cs> <walls dir> <out .bin>
"""
import os, struct, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import death2psp, objectives2psp, path2psp

def s(t):
    b = t.encode("utf-8"); assert len(b) < 65536
    return struct.pack("<H", len(b)) + b

def f3(v):                                                   # the C tables printed floats with %.3f
    return struct.pack("<f", float("%.3f" % v))

def build(death_dir, rm108, rm16, walls, out):
    strings = death2psp.load_strings(os.path.join(death_dir, "Strings.txt"))
    deaths = death2psp.parse(os.path.join(death_dir, "ImageData.txt"), strings)
    o = bytearray(b"PTBL" + struct.pack("<I", 1))
    o += struct.pack("<I", len(deaths))
    for dt, ch, img, caps in deaths:
        o += s(dt) + struct.pack("<i", ch) + s("tex/" + img.replace(".png", ".ptex")) + struct.pack("<I", len(caps))
        for c in caps: o += s(c)
    pieces = []
    for name in path2psp.PIECES:
        p = os.path.join(walls, name + "_prefab.prefab")
        if name == "temple": p = os.path.join(walls, "..", "temple", "temple_prefab.prefab")
        if os.path.exists(p): pieces.append((name, path2psp.parse(p)))
        else: print("missing", name)
    o += struct.pack("<I", len(pieces))
    for name, regs in pieces:
        o += s(name) + struct.pack("<I", len(regs))
        for r in regs:
            q = r["obst"]
            o += struct.pack("<I", len(r["pts"])) + b"".join(f3(x) + f3(z) for x, z in r["pts"]) + f3(r["h"])
            o += bytes([1 if q else 0, q["jump"] if q else 0, q["slide"] if q else 0, q["kill"] if q else 0])
    objs = objectives2psp.collect(rm108, rm16, ["glitch"])
    o += struct.pack("<I", len(objs))
    for aid, name, pre, post, hid in objs:
        o += s(aid) + s(name) + s(pre) + s(post) + struct.pack("<i", 1 if hid else 0)
    os.makedirs(os.path.dirname(out) or ".", exist_ok=True)
    open(out, "wb").write(bytes(o))
    print(f"tables.bin: {len(deaths)} death entries, {len(pieces)} path pieces, {len(objs)} objectives, {len(o)} bytes")

if __name__ == "__main__":
    build(*sys.argv[1:6])
