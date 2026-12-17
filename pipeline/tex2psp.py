"""PNG -> PSP texture (.ptex): power-of-two, CLUT4/CLUT8 palette, swizzled.

File layout (little endian):
  char[4] 'PTEX'
  u16 width, u16 height      texture size (power of two, <= 512)
  u16 src_w, u16 src_h       original image area inside the texture (for UVs)
  u8  format                 4 = CLUT4 (GU_PSM_T4), 8 = CLUT8 (GU_PSM_T8)
  u8  swizzled               1 if data is swizzled (use sceGuTexMode(fmt,0,0,1))
  u16 clut_entries           16 or 256
  u32 clut[clut_entries]     ABGR8888 (GU_PSM_8888), 16-byte aligned count
  u8  data[]                 indices, row pitch = width
Usage: tex2psp.py in.png out.ptex [--max 256] [--bpp 4|8|auto]
"""
import argparse, struct, sys
from PIL import Image
import numpy as np

def pow2_ceil(n):
    p = 1
    while p < n: p <<= 1
    return p

def swizzle(buf: bytes, row_bytes: int, height: int) -> bytes:
    """PSP swizzle: 16-byte x 8-row blocks, stored block-row by block-row."""
    src = np.frombuffer(buf, np.uint8).reshape(height, row_bytes)
    bh, bw = height // 8, row_bytes // 16
    blocks = src.reshape(bh, 8, bw, 16).transpose(0, 2, 1, 3)
    return blocks.tobytes()

def unswizzle(buf: bytes, row_bytes: int, height: int) -> bytes:
    bh, bw = height // 8, row_bytes // 16
    blocks = np.frombuffer(buf, np.uint8).reshape(bh, bw, 8, 16).transpose(0, 2, 1, 3)
    return blocks.reshape(height, row_bytes).tobytes()

def convert(src, dst, max_size=256, bpp="auto", mips=False, clamp=False, legacy=False):
    """legacy: the quantizer used before 2026-12-15 17:53 (octree for every image), for textures converted before then."""
    """clamp: flag bit 2 (swz & 4), the runner samples with GU_CLAMP (atlas quarters: no bleed across the cut)."""
    img = (src if isinstance(src, Image.Image) else Image.open(src)).convert("RGBA")
    sw, sh = img.size
    scale = min(1.0, max_size / max(sw, sh))
    if scale < 1.0:
        img = img.resize((max(1, round(sw * scale)), max(1, round(sh * scale))), Image.LANCZOS)
    sw, sh = img.size
    W, H = max(pow2_ceil(sw), 16), max(pow2_ceil(sh), 8)
    canvas = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    canvas.paste(img, (0, 0))

    colors = 16 if bpp == "4" else 256
    if bpp == "auto":
        uniq = len(set(canvas.getdata()))
        colors = 16 if uniq <= 16 or max(sw, sh) <= 32 else 256
    if not legacy and colors == 256 and canvas.getchannel("A").getextrema()[0] == 255:
        # fully opaque photo-like atlas: median cut + Floyd-Steinberg dithering hides the 256-colour banding
        q = canvas.convert("RGB").quantize(colors=256, method=Image.Quantize.MEDIANCUT, dither=Image.Dither.FLOYDSTEINBERG)
        pal = np.array(q.getpalette(rawmode="RGB")[:768] + [0] * 768, np.uint8)[:768].reshape(256, 3)
        pal = np.concatenate([pal, np.full((256, 1), 255, np.uint8)], axis=1)
    else:
        q = canvas.quantize(colors=colors, method=Image.Quantize.FASTOCTREE, dither=Image.Dither.NONE)
        pal = np.array(q.getpalette(rawmode="RGBA")[: colors * 4] + [0] * (colors * 4), np.uint8)[: colors * 4].reshape(colors, 4)
    idx = np.array(q, np.uint8)

    fmt = 4 if colors == 16 else 8
    if fmt == 4:
        if W < 32: W2 = 32; idx = np.pad(idx, ((0, 0), (0, W2 - W))); W = W2
        packed = (idx[:, 0::2] & 0x0F) | ((idx[:, 1::2] & 0x0F) << 4)  # low nibble = left pixel
        data, row_bytes = packed.astype(np.uint8).tobytes(), W // 2
    else:
        data, row_bytes = idx.tobytes(), W

    swz = 1 if row_bytes >= 16 and H % 8 == 0 else 0
    if swz: data = swizzle(data, row_bytes, H)
    nmip = 0
    if mips and fmt == 8 and swz and q.mode == "P":
        # extra levels (each half size, same palette, appended after level 0); flagged by swz bit 1; the loader derives the count
        lv = canvas.convert("RGB"); lw, lh = W, H
        while nmip < 4 and lw // 2 >= 16 and lh // 2 >= 8:
            lw //= 2; lh //= 2
            lv = lv.resize((lw, lh), Image.BOX)
            qi = np.array(lv.quantize(palette=q, dither=Image.Dither.NONE), np.uint8)
            data += swizzle(qi.tobytes(), lw, lh); nmip += 1
        if nmip: swz |= 2
    if clamp: swz |= 4

    clut = pal.astype(np.uint32)
    clut = (clut[:, 3] << 24) | (clut[:, 2] << 16) | (clut[:, 1] << 8) | clut[:, 0]  # ABGR
    with open(dst, "wb") as f:
        f.write(b"PTEX" + struct.pack("<HHHHBBH", W, H, sw, sh, fmt, swz, colors))
        f.write(clut.astype("<u4").tobytes())
        f.write(data)
    return W, H, fmt, swz

def decode(path):
    """Read a .ptex back to an RGBA PIL image (for verification)."""
    b = open(path, "rb").read()
    assert b[:4] == b"PTEX"
    W, H, sw, sh, fmt, swz, n = struct.unpack_from("<HHHHBBH", b, 4)
    off = 16  # 4-byte magic + 12-byte header
    clut = np.frombuffer(b, "<u4", n, off); off += n * 4
    row_bytes = W // 2 if fmt == 4 else W
    data = b[off: off + row_bytes * H]
    if swz & 1: data = unswizzle(data, row_bytes, H)
    a = np.frombuffer(data, np.uint8).reshape(H, row_bytes)
    if fmt == 4:
        idx = np.empty((H, W), np.uint8); idx[:, 0::2] = a & 0x0F; idx[:, 1::2] = a >> 4
    else:
        idx = a
    c = clut[idx]
    rgba = np.stack([c & 0xFF, (c >> 8) & 0xFF, (c >> 16) & 0xFF, c >> 24], -1).astype(np.uint8)
    return Image.fromarray(rgba, "RGBA").crop((0, 0, sw, sh))

if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("src"); ap.add_argument("dst")
    ap.add_argument("--max", type=int, default=256)
    ap.add_argument("--bpp", default="auto", choices=["4", "8", "auto"])
    a = ap.parse_args()
    print(convert(a.src, a.dst, a.max, a.bpp))
