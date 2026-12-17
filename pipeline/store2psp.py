"""Store item icons -> psp/runner/ui/store.ptex: 9 icons of 36x36 in one row of 40 px cells (512x64 CLUT8 texture).
Order (index = cell): Vacuum, Invincibility, CoinBonus, Boost, AngelWings, HeadStart, HeadStartMega, PermaWings.
Usage: store2psp.py <Resources dir with egUI_Buttons2x.png/.json> <out dir>"""
import json, os, sys
from PIL import Image
import tex2psp

ICONS = ["Vacuum", "Invincibility", "CoinBonus", "Boost", "AngelWings", "HeadStart", "HeadStartMega", "PermaWings", "CoinValue",
         "Guy", "Girl", "BigB", "China", "Indi", "Conq", "Football"]
CELL, SIZE = 40, 36

def main():
    src, out = sys.argv[1], sys.argv[2]
    sheet = Image.open(os.path.join(src, "egUI_Buttons2x.png")).convert("RGBA")
    frames = json.load(open(os.path.join(src, "egUI_Buttons2x.json"), encoding="utf-8-sig"))["frames"]
    atlas = Image.new("RGBA", (512, 128), (0, 0, 0, 0))
    for i, n in enumerate(ICONS):
        f = frames[f"storeItem{n}@2x.png"]["frame"]
        im = sheet.crop((f["x"], f["y"], f["x"] + f["w"], f["y"] + f["h"])).convert("RGBa")
        im = im.resize((SIZE, SIZE), Image.LANCZOS).convert("RGBA")
        atlas.paste(im, ((i % 8) * CELL + 2, (i // 8) * 64 + 2))
    png = os.path.join(out, "store.png"); atlas.save(png)
    print(tex2psp.convert(png, os.path.join(out, "store.ptex"), 512, "8"))

if __name__ == "__main__":
    main()
