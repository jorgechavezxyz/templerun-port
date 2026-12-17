"""Write mesh/water.pmsh: one 200 x 200 tile of the original Water Plane.

Original (GamePlay.unity "Water Plane"): Unity's built-in 10-unit Plane scaled 200 -> 2000 x 2000 units at y = -30.5,
material Water (terrainTexture, tiling 30), so the texture repeats every 2000 / 30 = 66.7 units. The runner draws 5 x 5 of
these tiles on a 200 grid around the camera (main.c), so a tile carries 200 / 66.7 = 3 repeats and the tiles join without
seams. 11 x 11 vertices (20-unit spacing) keep the PSP's per-vertex fog smooth across the plane.

Usage: make_water.py OUT.pmsh
"""
import struct, sys
import numpy as np

def main(dst):
    n, size, reps = 11, 200.0, 200.0 / (2000.0 / 30.0)
    g = np.linspace(-size / 2, size / 2, n)
    V = np.zeros(n * n, dtype=[("u", "<f4"), ("v", "<f4"), ("c", "<u4"), ("p", "<f4", 3)])
    k = 0
    for j in range(n):
        for i in range(n):
            V[k] = (i / (n - 1) * reps, j / (n - 1) * reps, 0xffffffff, (g[i], 0.0, g[j])); k += 1
    idx = []
    for j in range(n - 1):
        for i in range(n - 1):
            a = j * n + i; b = a + 1; c = a + n; d = c + 1
            idx += [a, c, b, b, c, d]             # wound to face up under the runner's CCW culling (same as the old file)
    I = np.array(idx, "<u2")
    with open(dst, "wb") as f:
        f.write(b"PMSH" + struct.pack("<HHII", 1, 1, len(V), len(I)))
        f.write(struct.pack("<6f", -size / 2, 0, -size / 2, size / 2, 0, size / 2))
        f.write(struct.pack("<32sII", b"terrainTexture", 0, len(I)))
        f.write(V.tobytes()); f.write(I.tobytes())
    print(dst, len(V), "verts", len(I) // 3, "tris,", round(reps, 3), "repeats per tile")

if __name__ == "__main__":
    main(sys.argv[1])
