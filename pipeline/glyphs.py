"""PlayStation-style button glyphs for the PSP prompts (packed into hud.ptex by hud2psp.py).
Face buttons: dark disc with the coloured symbol (cross blue, circle red, square pink, triangle green); D-pad with the
used directions lit; L / R shoulder tabs; START / SELECT pills; the analog nub. Drawn at 8x and downsampled."""
from PIL import Image, ImageDraw, ImageFont
import math

K = 8
S = 16                                  # glyph height in PSP pixels
COL = {"cross": (124, 178, 232), "circle": (255, 102, 102), "square": (226, 140, 206), "triangle": (64, 214, 160)}

def _font(px):
    for f in ("C:/Windows/Fonts/arialbd.ttf", "C:/Windows/Fonts/segoeuib.ttf", "DejaVuSans-Bold.ttf"):
        try: return ImageFont.truetype(f, px)
        except OSError: pass
    return ImageFont.load_default()

def _down(im, w, h): return im.convert("RGBa").resize((w, h), Image.LANCZOS).convert("RGBA")

def _disc(d, box):
    x0, y0, x1, y1 = box
    d.ellipse(box, fill=(18, 18, 20, 255))
    d.ellipse((x0, y0, x1, y1), outline=(110, 110, 116, 255), width=K)
    d.ellipse((x0 + K * 1.2, y0 + K * 1.2, x1 - K * 1.2, y1 - K * 1.2), outline=(40, 40, 44, 255), width=K // 2)

def face(name):
    n = S * K; im = Image.new("RGBA", (n, n), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    _disc(d, (0, 0, n - 1, n - 1))
    c = COL[name] + (255,); w = int(K * 1.75); m = n / 2; r = n * 0.25
    if name == "cross":
        for s in (1, -1): d.line((m - r, m - s * r, m + r, m + s * r), fill=c, width=w)
    elif name == "circle":
        d.ellipse((m - r, m - r, m + r, m + r), outline=c, width=w)
    elif name == "square":
        q = r * 0.9; d.rectangle((m - q, m - q, m + q, m + q), outline=c, width=w)
    else:
        rr = r * 1.12; pts = [(m + rr * math.cos(math.radians(a)), m + rr * 0.08 + rr * math.sin(math.radians(a))) for a in (-90, 30, 150)]
        d.line(pts + [pts[0]], fill=c, width=w, joint="curve")
    return _down(im, S, S)

def dpad(lit):
    n = S * K; im = Image.new("RGBA", (n, n), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    a = n * 0.34; m = n / 2
    arms = {"u": (m - a / 2, 0, m + a / 2, m), "d": (m - a / 2, m, m + a / 2, n - 1),
            "l": (0, m - a / 2, m, m + a / 2), "r": (m, m - a / 2, n - 1, m + a / 2)}
    o = K * 1.1
    for k, (x0, y0, x1, y1) in arms.items():               # dark outline, then the arm
        d.rounded_rectangle((x0 - o, y0 - o, x1 + o, y1 + o), K * 2, fill=(18, 18, 20, 255))
    for k, (x0, y0, x1, y1) in arms.items():
        on = k in lit or not lit
        d.rounded_rectangle((x0, y0, x1, y1), K * 1.5, fill=(250, 250, 252, 255) if on else (52, 52, 58, 255))   # unlit arms dark so the used directions read at 16 px
    d.rectangle((m - a / 2, m - a / 2, m + a / 2, m + a / 2), fill=(200, 200, 206, 255) if not lit else (70, 70, 76, 255))
    for k, (x0, y0, x1, y1) in arms.items():               # small arrow notch on each arm
        cx, cy = (x0 + x1) / 2, (y0 + y1) / 2; t = a * 0.22
        on = k in lit or not lit; c = (40, 40, 46, 255) if on else (34, 34, 38, 255)
        if k == "u": p = [(cx, cy - t), (cx - t, cy + t * 0.6), (cx + t, cy + t * 0.6)]
        elif k == "d": p = [(cx, cy + t), (cx - t, cy - t * 0.6), (cx + t, cy - t * 0.6)]
        elif k == "l": p = [(cx - t, cy), (cx + t * 0.6, cy - t), (cx + t * 0.6, cy + t)]
        else: p = [(cx + t, cy), (cx - t * 0.6, cy - t), (cx - t * 0.6, cy + t)]
        d.polygon(p, fill=c)
    return _down(im, S, S)

def shoulder(letter):
    w, h = 22, S; im = Image.new("RGBA", (w * K, h * K), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    W, H = w * K, h * K
    pts = [(K * 3, K), (W - K * 3, K), (W - K, H - K), (K, H - K)] if True else []
    d.rounded_rectangle((K * 0.5, K * 1.5, W - K * 0.5, H - K * 0.5), K * 4, fill=(110, 110, 116, 255))
    d.rounded_rectangle((K * 1.5, K * 2.5, W - K * 1.5, H - K * 1.5), K * 3.2, fill=(22, 22, 24, 255))
    f = _font(int(H * 0.62)); tw = d.textlength(letter, font=f)
    d.text(((W - tw) / 2, H * 0.17), letter, font=f, fill=(240, 240, 240, 255))
    return _down(im, w, h)

def pill(text, w):
    h = S; im = Image.new("RGBA", (w * K, h * K), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    W, H = w * K, h * K
    d.rounded_rectangle((0, K * 2, W - 1, H - K * 2), (H - K * 4) / 2, fill=(110, 110, 116, 255))
    d.rounded_rectangle((K, K * 3, W - 1 - K, H - K * 3), (H - K * 6) / 2, fill=(22, 22, 24, 255))
    f = _font(int(H * 0.44)); tw = d.textlength(text, font=f)
    d.text(((W - tw) / 2, H * 0.27), text, font=f, fill=(240, 240, 240, 255))
    return _down(im, w, h)

def nub():
    n = S * K; im = Image.new("RGBA", (n, n), (0, 0, 0, 0)); d = ImageDraw.Draw(im)
    d.ellipse((0, 0, n - 1, n - 1), fill=(18, 18, 20, 255))
    d.ellipse((K * 1.5, K * 1.5, n - 1 - K * 1.5, n - 1 - K * 1.5), fill=(150, 150, 156, 255))
    d.ellipse((K * 4, K * 4, n - 1 - K * 4, n - 1 - K * 4), fill=(196, 196, 202, 255))
    m = n / 2; t = K * 1.6
    for dx, dy in ((0, -1), (0, 1), (-1, 0), (1, 0)):       # arrows round the nub: "move"
        cx, cy = m + dx * n * 0.36, m + dy * n * 0.36
        if dy: p = [(cx, cy + dy * t), (cx - t, cy - dy * t * 0.5), (cx + t, cy - dy * t * 0.5)]
        else: p = [(cx + dx * t, cy), (cx - dx * t * 0.5, cy - t), (cx - dx * t * 0.5, cy + t)]
        d.polygon(p, fill=(30, 30, 34, 255))
    return _down(im, S, S)

def make():
    out = [("g_" + n, face(n)) for n in ("cross", "circle", "square", "triangle")]
    for name, lit in (("dpad", ""), ("dpad_ud", "ud"), ("dpad_lr", "lr"), ("dpad_u", "u"), ("dpad_d", "d"), ("dpad_l", "l"), ("dpad_r", "r")):
        out.append(("g_" + name, dpad(lit)))
    out += [("g_l", shoulder("L")), ("g_r", shoulder("R")), ("g_start", pill("START", 34)), ("g_select", pill("SELECT", 38)), ("g_nub", nub())]
    return out

if __name__ == "__main__":
    items = make(); W = sum(i.width + 4 for _, i in items)
    sheet = Image.new("RGBA", (W, S), (70, 90, 70, 255)); x = 0
    for _, im in items: sheet.alpha_composite(im, (x, 0)); x += im.width + 4
    sheet.resize((sheet.width * 4, S * 4), Image.NEAREST).save("glyph_preview.png")
