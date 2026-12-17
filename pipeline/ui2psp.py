"""Original UI art -> one PSP atlas: ui.ptex (CLUT8, swizzled) + ui.tbl (frame and glyph table).

Reads the user's own 1.0.8 data (Unity asset files: Texture2D atlases plus their TextAsset layouts), halves the
2x iPhone art to roughly PSP size (480x272), and packs the frames listed in FRAMES and the two Cheboygan bitmap
fonts into a single 512x512 texture.

ui.tbl (little endian):
  char[4] 'PUIT'
  u16 nframes, u16 nfonts, u16 atlas_w, u16 atlas_h
  frames:  nframes x { char name[28]; u16 x, y, w, h }                    36 bytes each
  fonts:   nfonts  x { char name[28]; u16 nglyphs, line_height, base, pad } 36 bytes each, then
           nglyphs x { u16 id; u16 x, y, w, h; s16 xoff, yoff, xadv }       16 bytes each
All numbers are already in the halved (PSP) pixel scale.

Usage: ui2psp.py <Unity data dir | .apk> <out dir> [--scale 0.5] [--preview preview.png]
"""
import argparse, json, os, re, struct, sys, tempfile, zipfile
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tex2psp

# (atlas texture / TextAsset name, frame name, output name)
FRAMES = [
    ("egUI_Buttons2x", "pausedHeader@2x", "pausedHeader"),
    ("egUI_Buttons2x", "pausedResumeButton@2x", "resumeButton"),
    ("egUI_Buttons2x", "pausedNewGameButton@2x", "newGameButton"),
    ("egUI_Buttons2x", "endGameMainMenuButton@2x", "mainMenuButton"),
    ("egUI_Buttons2x", "statsHeader@2x", "statsHeader"),
    ("egUI_Buttons2x", "optionsHeader@2x", "optionsHeader"),
    ("egUI_Buttons2x", "achievementsHeader@2x", "objectivesHeader"),
    ("egUI_Buttons2x", "achievementCheckboxEmpty@2x", "checkEmpty"),
    ("egUI_Buttons2x", "achievementCheckboxFull@2x", "checkFull"),
    ("egUI_Buttons2x", "on", "switchOn"),
    ("egUI_Buttons2x", "off", "switchOff"),
    ("egUI_Buttons2x", "vol_bar", "volBar"),
    ("egUI_Buttons2x", "on_btn", "knobOn"),
    ("egUI_Buttons2x", "off_btn", "knobOff"),
    ("egUI_Buttons2x", "coinSmall@2x", "coinSmall"),
    ("InterfaceTexture2x", "pause", "pauseIcon"),
    ("InterfaceTexture2x", "coin", "coin"),
    ("InterfaceTexture2x", "scoreboardPanelScore", "panelScore"),
    ("InterfaceTexture2x", "scoreboardPanelCoins", "panelCoins"),
    ("InterfaceTexture2x", "scoreboardPanelAngelWings", "panelWings"),
    ("InterfaceTexture2x", "messageHighScore", "msgHighScore"),
    ("InterfaceTexture2x", "messageNiceJob", "msgNiceJob"),
    ("InterfaceTexture2x", "messageTryAgain", "msgTryAgain"),
    ("InterfaceTexture2x", "idol", "idol"),
]
# (font TextAsset, FontAtlas2x frame holding its page, output name)
FONTS = [("Cheboygan_Arty2x", "Cheboygan_Arty", "arty"), ("Cheboygan_White2x", "Cheboygan_White", "white")]

def load_unity(src):
    import UnityPy
    if src.lower().endswith((".apk", ".zip")):
        tmp = tempfile.mkdtemp(prefix="ui2psp_")
        zipfile.ZipFile(src).extractall(tmp)
        src = os.path.join(tmp, "assets", "bin", "Data")
    env = UnityPy.load(src)
    tex, txt = {}, {}
    for o in env.objects:
        if o.type.name == "Texture2D":
            t = o.read(); tex[t.m_Name] = t.image.convert("RGBA")
        elif o.type.name == "TextAsset":
            t = o.read(); b = t.m_Script
            txt[t.m_Name] = b if isinstance(b, str) else b.decode("utf-8", "replace")
    return tex, txt

def frames_of(txt, name):
    d = json.loads(txt[name].lstrip("﻿"))["frames"]
    out = {}
    for k, v in d.items():
        assert not v.get("rotated"), f"{name}/{k} is rotated"
        out[k[:-4] if k.endswith(".png") else k] = v
    return out

def shrink(img, scale):
    if scale == 1.0: return img
    w, h = max(1, round(img.width * scale)), max(1, round(img.height * scale))
    return img.convert("RGBa").resize((w, h), Image.LANCZOS).convert("RGBA")   # premultiplied: no dark fringes

def bmfont(text):
    chars, common = [], {}
    for line in text.splitlines():
        if line.startswith("common"):
            common = {k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", line)}
        elif line.startswith("char "):
            chars.append({k: int(v) for k, v in re.findall(r"(\w+)=(-?\d+)", line)})
    return common, chars

def pack(items, W, H, gutter=2):
    """MaxRects (best short side fit), largest area first. items: list of (key, PIL image).
    Returns ({key: (x, y)}, lowest used row). Each image reserves a `gutter` margin on its right and bottom."""
    free = [(0, 0, W, H)]; pos = {}; used = 0
    for key, im in sorted(items, key=lambda it: -(it[1].width * it[1].height)):
        w, h = im.width + gutter, im.height + gutter
        best = None
        for fx, fy, fw, fh in free:
            if w <= fw and h <= fh:
                score = (min(fw - w, fh - h), max(fw - w, fh - h))
                if best is None or score < best[0]: best = (score, fx, fy)
        if best is None: raise SystemExit(f"atlas full at {key}: {W}x{H} is too small")
        _, x, y = best; pos[key] = (x, y); used = max(used, y + im.height)
        nxt = []
        for fx, fy, fw, fh in free:
            if x >= fx + fw or x + w <= fx or y >= fy + fh or y + h <= fy: nxt.append((fx, fy, fw, fh)); continue
            if x > fx: nxt.append((fx, fy, x - fx, fh))
            if x + w < fx + fw: nxt.append((x + w, fy, fx + fw - x - w, fh))
            if y > fy: nxt.append((fx, fy, fw, y - fy))
            if y + h < fy + fh: nxt.append((fx, y + h, fw, fy + fh - y - h))
        free = [r for r in nxt if not any(o != r and r[0] >= o[0] and r[1] >= o[1] and r[0] + r[2] <= o[0] + o[2] and r[1] + r[3] <= o[1] + o[3] for o in nxt)]
    return pos, used

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("src"); ap.add_argument("out")
    ap.add_argument("--scale", type=float, default=0.5)
    ap.add_argument("--preview")
    a = ap.parse_args()
    tex, txt = load_unity(a.src)
    items, meta = [], {}
    for atlas, frame, out in FRAMES:
        fr = frames_of(txt, atlas)
        if frame not in fr: print("missing frame", atlas, frame); continue
        f = fr[frame]["frame"]
        im = tex[atlas].crop((f["x"], f["y"], f["x"] + f["w"], f["y"] + f["h"]))
        items.append((("f", out), shrink(im, a.scale)))
    fonts = []
    fa = frames_of(txt, "FontAtlas2x")
    for asset, page, fname in FONTS:
        common, chars = bmfont(txt[asset])
        fr = fa[page]; f, ss = fr["frame"], fr["spriteSourceSize"]
        glyphs = []
        for c in chars:
            if c["width"] == 0 or c["height"] == 0:
                glyphs.append((c, None)); continue
            ax, ay = f["x"] + c["x"] - ss["x"], f["y"] + c["y"] - ss["y"]
            im = tex["FontAtlas2x"].crop((ax, ay, ax + c["width"], ay + c["height"]))
            im = shrink(im, a.scale)
            items.append((("g", fname, c["id"]), im)); glyphs.append((c, im))
        fonts.append((fname, common, glyphs))
    W = H = 512
    area = {}
    for key, im in items: area[key[1] if key[0] == "g" else "frames"] = area.get(key[1] if key[0] == "g" else "frames", 0) + im.width * im.height
    print("pixel area by group (atlas = 262144):", area)
    pos, used = pack(items, W, H)
    atlas = Image.new("RGBA", (W, H), (0, 0, 0, 0))
    lut = dict(items)
    for key, (x, y) in pos.items(): atlas.paste(lut[key], (x, y))
    print(f"{len(items)} images packed, {used}/{H} rows used")

    s = a.scale
    tbl = bytearray(b"PUIT" + struct.pack("<HHHH", len([k for k in pos if k[0] == "f"]), len(fonts), W, H))
    for key in sorted(k for k in pos if k[0] == "f"):
        x, y = pos[key]; im = lut[key]
        tbl += key[1].encode()[:27].ljust(28, b"\0") + struct.pack("<HHHH", x, y, im.width, im.height)
    for fname, common, glyphs in fonts:
        gl = []
        for c, im in glyphs:
            xo, yo, xa = round(c["xoffset"] * s), round(c["yoffset"] * s), round(c["xadvance"] * s)
            if im is None: gl.append(struct.pack("<HHHHHhhh", c["id"], 0, 0, 0, 0, xo, yo, xa)); continue
            x, y = pos[("g", fname, c["id"])]
            gl.append(struct.pack("<HHHHHhhh", c["id"], x, y, im.width, im.height, xo, yo, xa))
        tbl += fname.encode().ljust(28, b"\0") + struct.pack("<HHHH", len(gl), round(common["lineHeight"] * s), round(common["base"] * s), 0)
        tbl += b"".join(gl)
    os.makedirs(a.out, exist_ok=True)
    png = os.path.join(a.out, "ui.png"); atlas.save(png)
    print("ptex", tex2psp.convert(png, os.path.join(a.out, "ui.ptex"), 512, "8"))
    open(os.path.join(a.out, "ui.tbl"), "wb").write(tbl)
    if a.preview:
        bg = Image.new("RGBA", (W, H), (40, 30, 20, 255)); bg.alpha_composite(atlas); bg.save(a.preview)
    print("ui.tbl", len(tbl), "bytes")

if __name__ == "__main__":
    main()
