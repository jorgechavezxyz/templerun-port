"""Dump a Unity YAML scene's GameObject hierarchy with local positions/scales and NGUI sprite names.
Usage: scene_dump.py <scene.unity> <root name substring> [max depth]"""
import re, sys, yaml
txt = open(sys.argv[1], encoding="utf-8").read()
objs = {}
for part in re.split(r"^--- !u!", txt, flags=re.M)[1:]:
    head, _, body = part.partition("\n")
    m = re.match(r"(\d+) &(\d+)", head)
    if not m: continue
    try: d = yaml.safe_load(body)
    except Exception: continue
    objs[int(m.group(2))] = (int(m.group(1)), d)
go = {i: d["GameObject"] for i, (c, d) in objs.items() if c == 1 and d and "GameObject" in d}
tr = {}; gotr = {}
for i, (c, d) in objs.items():
    if c == 4 and d and "Transform" in d:
        t = d["Transform"]; tr[i] = t; gotr[t["m_GameObject"]["fileID"]] = i
extra = {}
for i, (c, d) in objs.items():
    if c == 114 and d and "MonoBehaviour" in d:
        mb = d["MonoBehaviour"]; g = mb["m_GameObject"]["fileID"]
        info = {k: mb[k] for k in ("mSpriteName", "spriteName", "mText", "text", "mSprite") if k in mb}
        for k in ("mSpriteName", "mText", "lineWidth", "mSize"):
            if k in mb: info[k] = mb[k]
        if info: extra.setdefault(g, []).append(info)
kids = {}
for i, t in tr.items(): kids.setdefault(t["m_Father"]["fileID"], []).append(i)
def p(v): return "(%.0f,%.0f,%.0f)" % (v["x"], v["y"], v["z"])
def dump(tid, depth, maxd):
    t = tr[tid]; g = t["m_GameObject"]["fileID"]; name = str(go[g]["m_Name"])
    print("  " * depth + f"{name} pos{p(t['m_LocalPosition'])} sc{p(t['m_LocalScale'])}", extra.get(g, "") or "", "" if go[g].get("m_IsActive", 1) else "[inactive]")
    if depth < maxd:
        for k in kids.get(tid, []): dump(k, depth + 1, maxd)
roots = [i for i, t in tr.items() if t["m_Father"]["fileID"] == 0]
key = sys.argv[2].lower(); maxd = int(sys.argv[3]) if len(sys.argv) > 3 else 4
def find(tid):
    t = tr[tid]; name = str(go[t["m_GameObject"]["fileID"]]["m_Name"])
    if key in name.lower(): return [tid]
    out = []
    for k in kids.get(tid, []): out += find(k)
    return out
for r in roots:
    for f in find(r): dump(f, 0, maxd)
