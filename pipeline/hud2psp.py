"""In-game HUD art (totem, scoreboard, vines, start buttons, bonus banners) -> psp/runner/ui/hud.ptex + hud.tbl.
Same table format as ui2psp.py but frame-only (loaded with ui_init_extra). 2x art scaled by 0.2833 (272 px / 960 UI units) with premultiplied alpha.
Usage: hud2psp.py <Resources dir with InterfaceTexture2x.png/.json> <out dir> [--scale 0.5]"""
import tempfile, json, os, struct, sys
from PIL import Image
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import tex2psp
from ui2psp import pack, shrink
import glyphs

FRAMES = ["totem", "totemProgress", "totemProgressCap", "totemEmblem1", "totemEmblem2", "totemEmblem3", "totemEmblem4",
          "scoreboard", "jungleA", "jungleB", "jungleC", "bonus100", "bonus250", "bonus500", "bonus1000", "messageBoard",
          "headstartButton", "headstartMegaButton", "permaWingsButton",
          "scoreboardPanelScore", "scoreboardPanelCoins", "scoreboardPanelAngelWings", "pause", "idol", "sparkleParticle", "arrowLeft", "arrowRight", "arrowUp", "arrowDown"]
# PSP: the corner HUD (totem, scoreboard, vines, wings plank, idol) is drawn larger than the original for the small screen; main.c
# places these with HK = 1.2 (HUD_K) and the idol with an extra IDOL_K. Rendered at that size here so nothing is stretched on the PSP.
HUD_K = 1.2
IDOL_K = 1.1
CORNER = {"totem", "totemProgress", "totemProgressCap", "totemEmblem1", "totemEmblem2", "totemEmblem3", "totemEmblem4",
          "scoreboard", "jungleA", "jungleB", "jungleC", "scoreboardPanelScore", "scoreboardPanelCoins", "scoreboardPanelAngelWings",
          "pause", "idol"}
TUTORIAL = ["instructionsTurn", "instructionsJump", "instructionsSlide", "instructionsTilt", "instructionsMeter", "instructionsFinished"]   # Tutorial.png/.json

def main():
    src, out = sys.argv[1], sys.argv[2]
    scale = float(sys.argv[sys.argv.index("--scale") + 1]) if "--scale" in sys.argv else 0.2833   # the UI camera is orthographic size 480 (960 units tall): 272/960 px per unit of the 2x art
    sheet = Image.open(os.path.join(src, "InterfaceTexture2x.png")).convert("RGBA")
    fr = json.load(open(os.path.join(src, "InterfaceTexture2x.json"), encoding="utf-8-sig"))["frames"]
    items = []
    for n in FRAMES:
        k = n + ".png" if n + ".png" in fr else n + "@2x.png"
        f = fr[k]["frame"]
        k = scale * (HUD_K if n in CORNER else 1.0) * (IDOL_K if n == "idol" else 1.0)
        items.append((n, shrink(sheet.crop((f["x"], f["y"], f["x"] + f["w"], f["y"] + f["h"])), k)))
    tsheet = Image.open(os.path.join(src, "Tutorial.png")).convert("RGBA")
    tfr = json.load(open(os.path.join(src, "Tutorial.json"), encoding="utf-8-sig"))["frames"]
    for n in TUTORIAL:
        f = tfr[n + ".png"]["frame"]
        items.append((n, shrink(tsheet.crop((f["x"], f["y"], f["x"] + f["w"], f["y"] + f["h"])), scale)))
    # TutorialTiltSprite: tilt1..tilt9 at 10 fps (FrameNamePrefix "tilt", FirstFrame 1, Frames 9). The frames are trimmed by
    # different amounts, so each is put back on one shared box (the union of their trim rects) to keep the animation steady.
    ss = [tfr["tilt%d.png" % i]["spriteSourceSize"] for i in range(1, 10)]
    ux0 = min(s["x"] for s in ss); uy0 = min(s["y"] for s in ss)
    ux1 = max(s["x"] + s["w"] for s in ss); uy1 = max(s["y"] + s["h"] for s in ss)
    for i in range(1, 10):
        f = tfr["tilt%d.png" % i]["frame"]; s = ss[i - 1]
        box = Image.new("RGBA", (ux1 - ux0, uy1 - uy0), (0, 0, 0, 0))
        box.paste(tsheet.crop((f["x"], f["y"], f["x"] + f["w"], f["y"] + f["h"])), (s["x"] - ux0, s["y"] - uy0))
        items.append(("tilt%d" % i, shrink(box, scale)))
    c1x, c1y = ss[0]["x"] + ss[0]["w"] / 2, ss[0]["y"] + ss[0]["h"] / 2      # the scene object is pixel-perfect on tilt1
    print("tilt box offset from tilt1 centre (2x px, y down): %.1f %.1f" % ((ux0 + ux1) / 2 - c1x, (uy0 + uy1) / 2 - c1y))
    cdsheet = Image.open(os.path.join(src, "fontCountdown.png")).convert("RGBA")      # Countdown atlas: 128 px cells, 1 and 2 on the top row, 3 and 4 below
    for n, (cx, cy) in (("countdown1", (0, 0)), ("countdown2", (128, 0)), ("countdown3", (0, 128))):
        items.append((n, shrink(cdsheet.crop((cx, cy, cx + 128, cy + 128)), scale)))
    items += glyphs.make()                                       # PlayStation-style button prompts
    W, H = 512, 512
    pos, used = pack(items, W, H)
    atlas = Image.new("RGBA", (W, H), (0, 0, 0, 0)); tbl = bytearray()
    for n, im in items:
        x, y = pos[n]; atlas.paste(im, (x, y))
        tbl += n.encode()[:27].ljust(28, b"\0") + struct.pack("<HHHH", x, y, im.width, im.height)
    fd, png = tempfile.mkstemp(suffix="_hud_atlas.png"); os.close(fd)   # own temp file: builds can run side by side
    try:
        atlas.save(png); print("ptex", tex2psp.convert(png, os.path.join(out, "hud.ptex"), 512, "8"), "rows used", used)
    finally:
        os.remove(png)
    open(os.path.join(out, "hud.tbl"), "wb").write(b"PUIT" + struct.pack("<HHHH", len(items), 0, W, H) + bytes(tbl))
    for n, im in items: print(n, im.size)

if __name__ == "__main__":
    main()
