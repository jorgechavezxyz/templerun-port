"""Batch-convert an AssetRipper PrimaryContent export into PSP assets.
Usage: convert_all.py <export_dir> <out_dir> [--max 256]
Writes out_dir/tex/*.ptex, out_dir/mesh/*.pmsh, out_dir/preview/*.png (decoded textures)
and out_dir/report.txt (sizes, failures, VRAM total).
"""
import argparse, os, sys, glob, traceback
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tex2psp, mesh2psp

ap = argparse.ArgumentParser(); ap.add_argument("src"); ap.add_argument("out"); ap.add_argument("--max", type=int, default=256)
ap.add_argument("--mips", default="Temple_Run_Material,Temple_Run_Trees_Material,Water", help="comma list of texture names that get mip levels")
ap.add_argument("--meshes", help="file with the mesh names to convert (one per line); default: all")
ap.add_argument("--no-tex", action="store_true", help="meshes only: skip textures (and embedded textures) and previews")
a = ap.parse_args(); MIPS = set(x for x in a.mips.split(",") if x)
ONLY = set(open(a.meshes).read().split()) if a.meshes else None
for d in ("tex", "mesh", "preview"): os.makedirs(os.path.join(a.out, d), exist_ok=True)
lines, fails, tex_bytes, mesh_bytes, tris = [], [], 0, 0, 0

for p in ([] if a.no_tex else sorted(glob.glob(os.path.join(a.src, "**", "*.png"), recursive=True))):
    name = os.path.splitext(os.path.basename(p))[0]
    dst = os.path.join(a.out, "tex", name + ".ptex")
    try:
        W, H, fmt, swz = tex2psp.convert(p, dst, a.max, mips=name in MIPS)
        tex2psp.decode(dst).save(os.path.join(a.out, "preview", name + ".png"))
        sz = os.path.getsize(dst); tex_bytes += sz
        lines.append(f"TEX  {name:50s} {W}x{H} T{fmt} swz={swz} {sz} B")
    except Exception as e:
        fails.append(f"TEX  {name}: {e}")

for p in sorted(glob.glob(os.path.join(a.src, "**", "*.glb"), recursive=True)):
    name = os.path.splitext(os.path.basename(p))[0]
    if ONLY is not None and name not in ONLY: continue
    dst = os.path.join(a.out, "mesh", name + ".pmsh")
    try:
        nv, nt, ns = mesh2psp.convert(p, dst)
        for tname, png in ({} if a.no_tex else mesh2psp.embedded_images(p)).items():
            tdst = os.path.join(a.out, "tex", tname + ".ptex")
            if tname and not os.path.exists(tdst):
                tmp = os.path.join(a.out, "preview", tname + "_src.png")
                open(tmp, "wb").write(png)
                W, H, fmt, swz = tex2psp.convert(tmp, tdst, a.max, mips=tname in MIPS)
                os.remove(tmp)
                tex2psp.decode(tdst).save(os.path.join(a.out, "preview", tname + ".png"))
                tex_bytes += os.path.getsize(tdst)
                lines.append(f"TEX  {tname:50s} {W}x{H} T{fmt} swz={swz} (embedded)")
        info = mesh2psp.read(dst); assert info["vertices"] == nv
        mesh_bytes += info["size"]; tris += nt
        lines.append(f"MESH {name:50s} v={nv} tris={nt} sub={ns} {info['size']} B")
    except Exception as e:
        fails.append(f"MESH {name}: {e}")

summary = [f"textures: {sum(l.startswith('TEX') for l in lines)} ok, {tex_bytes/1024:.0f} KiB total (VRAM budget ~1 MiB)",
           f"meshes:   {sum(l.startswith('MESH') for l in lines)} ok, {mesh_bytes/1024:.0f} KiB, {tris} triangles total",
           f"failures: {len(fails)}"]
open(os.path.join(a.out, "report.txt"), "w").write("\n".join(summary + [""] + fails + [""] + lines))
print("\n".join(summary + fails[:15]))
