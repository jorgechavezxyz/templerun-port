"""World effect sprites (EffectsTexture2x): shadow, landing dust, boost glow, magnet rings, pickup burst, angel / perma wings
-> psp/runner/ui/fx.ptex (512x512, 8-bit) + fx.pfx. Atlas art is half the 2x size; the table keeps the original source size and trim offset
so the quad is placed exactly as NGUI placed it.
Table: 'PFXT', u16 n, u16 W, u16 H, then per frame name[24], u16 x,y,w,h (atlas px), u16 srcW,srcH, offX,offY (original 2x px).
Usage: fx2psp.py <Resources dir with EffectsTexture2x.png/.json> <out dir> [pk]   (pk = power-up pickup sprites -> pk.ptex/pk.pfx)"""
import json, os, struct, sys
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tex2psp
from ui2psp import pack, shrink

NAMES = (["shadowSpot"] + ["boost%d" % i for i in range(1, 10)] + ["magnet%d" % i for i in range(1, 8)] +
         ["dustLand%d" % i for i in range(1, 10)] + ["pickupEffect%d" % i for i in range(1, 8)] +
         ["pickupAngelWings%d" % i for i in range(1, 6)] + ["permaWings%d" % i for i in range(1, 6)] +
         ["fire%d" % i for i in range(1, 11)])
PK_NAMES = ["pickupBoost", "pickupCoinBonus", "pickupInvincibility", "pickupVacuum"] + ["sparkle%d" % i for i in range(1, 12)] + ["safetyNet%d" % i for i in range(1, 6)]
S = 0.5

def main():
    src, out = sys.argv[1], sys.argv[2]
    base, names = ("pk", PK_NAMES) if len(sys.argv) > 3 and sys.argv[3] == "pk" else ("fx", NAMES)
    sheet = Image.open(os.path.join(src, "EffectsTexture2x.png")).convert("RGBA")
    fr = json.load(open(os.path.join(src, "EffectsTexture2x.json"), encoding="utf-8-sig"))["frames"]
    items, meta = [], {}
    for n in names:
        e = fr[n + ".png"]; f = e["frame"]; ss = e["spriteSourceSize"]; so = e["sourceSize"]
        items.append((n, shrink(sheet.crop((f["x"], f["y"], f["x"] + f["w"], f["y"] + f["h"])), S)))
        meta[n] = (so["w"], so["h"], ss["x"], ss["y"])
    W = H = 512
    pos, used = pack(items, W, H)
    atlas = Image.new("RGBA", (W, H), (0, 0, 0, 0)); tbl = bytearray()
    for n, im in items:
        x, y = pos[n]; atlas.paste(im, (x, y))
        tbl += n.encode()[:23].ljust(24, b"\0") + struct.pack("<HHHHHHHH", x, y, im.width, im.height, *meta[n])
    png = os.path.join(out, base + ".png"); atlas.save(png)
    print("ptex", tex2psp.convert(png, os.path.join(out, base + ".ptex"), 512, "8"), "rows used", used)
    open(os.path.join(out, base + ".pfx"), "wb").write(b"PFXT" + struct.pack("<HHH", len(items), W, H) + bytes(tbl))
    os.remove(png)

if __name__ == "__main__":
    main()
