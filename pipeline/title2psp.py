"""Title-screen art: six pieces of the 1.0.8 main-menu atlas (MainMenu2x.png), resized and shelf-packed into one 512 x 512
texture -> title/title.png + title.ptex (8-bit). The pieces and their atlas positions are listed in main.c (title_art[]).
This replays the steps first run by hand on 2026-12-15 (recovered for the rebuild kit); the output is byte-identical.
Usage: title2psp.py <MainMenu2x.png> <out dir>
"""
import os, sys
from collections import deque
import numpy as np
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tex2psp

ITEMS = [   # (name, crop box in the 1024 atlas, scale)
    ("logo",  (5, 5, 615, 330), 0.42),
    ("menu",  (630, 0, 1000, 390), 0.5),
    ("store", (245, 352, 475, 425), 0.5),
    ("idol",  (0, 395, 240, 580), 0.5),
    ("play",  (20, 580, 225, 662), 0.5),
    ("stats", (0, 660, 225, 740), 0.5),
]

def build(src_png, out_dir):
    src = Image.open(src_png).convert("RGBA")
    atlas = Image.new("RGBA", (512, 512), (0, 0, 0, 0))
    x = y = shelf_h = 0
    for _, box, s in ITEMS:                                  # simple shelf packing, 512 wide
        im = src.crop(box)
        im = im.resize((round(im.width * s), round(im.height * s)), Image.LANCZOS)
        if x + im.width > 512: x = 0; y += shelf_h; shelf_h = 0
        atlas.alpha_composite(im, (x, y))
        x += im.width + 2; shelf_h = max(shelf_h, im.height + 2)
    a = np.array(atlas)                                      # touch-ups made by hand on 2026-12-15, in the same order:
    alpha = a[:, :, 3] > 40; H, W = alpha.shape; seen = np.zeros_like(alpha, bool)
    for y0 in range(H):                                      # 1. drop specks (<= 40 px) bled in from neighbouring atlas art
        for x0 in range(W):
            if alpha[y0, x0] and not seen[y0, x0]:
                q = deque([(y0, x0)]); seen[y0, x0] = True; comp = []
                while q:
                    cy, cx = q.popleft(); comp.append((cy, cx))
                    for dy, dx in ((1, 0), (-1, 0), (0, 1), (0, -1)):
                        ny, nx = cy + dy, cx + dx
                        if 0 <= ny < H and 0 <= nx < W and alpha[ny, nx] and not seen[ny, nx]:
                            seen[ny, nx] = True; q.append((ny, nx))
                if len(comp) <= 40:
                    for cy, cx in comp: a[cy, cx, 3] = 0
    a[278:292, 210:232, 3] = 0                               # 2. clear a leftover patch beside the Play! art
    atlas = Image.fromarray(a)
    os.makedirs(out_dir, exist_ok=True)
    atlas.save(os.path.join(out_dir, "title.png"))
    tex2psp.convert(os.path.join(out_dir, "title.png"), os.path.join(out_dir, "title.ptex"), 512, bpp="8")

if __name__ == "__main__":
    build(sys.argv[1], sys.argv[2])
