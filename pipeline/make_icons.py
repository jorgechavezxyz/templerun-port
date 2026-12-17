"""PSP XMB art: ICON0.PNG (144x80) from the original app icon (1.9.6 APK, same idol as 1.0.8 but 192 px) and the
title-atlas logo; PIC1.PNG (480x272) from a port capture of the start temple. Output: psp/runner/ICON0.PNG, PIC1.PNG and
a copy of ICON0 in psp/runner/ui/icon0.png for the save data (sceUtilitySavedata icon0FileData)."""
import sys, io, glob, zipfile, os
from PIL import Image, ImageDraw, ImageFilter, ImageEnhance
sys.path.insert(0, os.path.dirname(__file__)); import tex2psp
APKS = r"C:/Users/Jorge Chavez/Downloads/temple run apks"
root = os.path.join(os.path.dirname(__file__), "..")
apk = zipfile.ZipFile(glob.glob(APKS + "/*1.9.6*.apk")[0])
idol = Image.open(io.BytesIO(apk.read("res/drawable-xxxhdpi-v4/app_icon.png"))).convert("RGBA")
atlas = tex2psp.decode(os.path.join(root, "psp/out/PSP/GAME/runner/title/title.ptex")).convert("RGBA")
logo = atlas.crop((0, 0, 256, 136)); logo = logo.crop(logo.getbbox())

def rounded(im, r):
    m = Image.new("L", im.size, 0); ImageDraw.Draw(m).rounded_rectangle((0, 0, im.size[0] - 1, im.size[1] - 1), r, fill=255)
    a = Image.new("RGBA", im.size); a.paste(im, (0, 0), Image.composite(im.getchannel("A"), m, m).point(lambda v: v)); return a

icon = Image.new("RGBA", (144, 80), (0, 0, 0, 0))
f = idol.resize((76, 76), Image.LANCZOS)
sh = Image.new("RGBA", (80, 80), (0, 0, 0, 0)); sh.paste((0, 0, 0, 150), (2, 2, 78, 78), f.getchannel("A")); sh = sh.filter(ImageFilter.GaussianBlur(2))
icon.alpha_composite(sh, (0, 1)); icon.alpha_composite(f, (2, 2))
lw = 66; lg = logo.resize((lw, round(logo.size[1] * lw / logo.size[0])), Image.LANCZOS)
gl = Image.new("RGBA", (lg.size[0] + 6, lg.size[1] + 6)); gl.paste((0, 0, 0, 200), (3, 3), lg.getchannel("A")); gl = gl.filter(ImageFilter.GaussianBlur(1.5))
ly = (80 - lg.size[1]) // 2
icon.alpha_composite(gl, (78 - 3, ly - 3)); icon.alpha_composite(lg, (78, ly))
icon.save(os.path.join(root, "psp/runner/ICON0.PNG")); icon.save(os.path.join(root, "psp/runner/ui/icon0.png"))

shot = Image.open(os.path.join(root, "shots/menu3d_3.png")).convert("RGB").crop((8, 51, 968, 595)).resize((480, 272), Image.LANCZOS)
shot = ImageEnhance.Brightness(shot).enhance(0.8)
shot.save(os.path.join(root, "psp/runner/PIC1.PNG"))
print("icon", icon.size, "pic1", shot.size)
