"""EBOOT.PBP packing (what pspsdk's pack-pbp does), so a build needs no PSP toolchain.
PBP: char[4] "\0PBP", u32 version 0x00010000, u32 offsets of PARAM.SFO, ICON0.PNG, ICON1.PMF, PIC0.PNG, PIC1.PNG,
SND0.AT3, DATA.PSP, DATA.PSAR; the parts follow back to back in that order (absent parts are empty).
prebuilt/DATA.PSP and prebuilt/PARAM.SFO come from compiling psp/ (make RELEASE=1, see .github/workflows/build.yml)."""
import struct

def split(pbp):
    """EBOOT.PBP bytes -> dict of its eight parts."""
    assert pbp[:4] == b"\0PBP"
    offs = list(struct.unpack_from("<8I", pbp, 8)) + [len(pbp)]
    names = ("PARAM.SFO", "ICON0.PNG", "ICON1.PMF", "PIC0.PNG", "PIC1.PNG", "SND0.AT3", "DATA.PSP", "DATA.PSAR")
    return {n: pbp[offs[i]:offs[i + 1]] for i, n in enumerate(names)}

def pack(sfo, data_psp, icon0=b"", pic1=b"", icon1=b"", pic0=b"", snd0=b"", psar=b""):
    parts = [sfo, icon0, icon1, pic0, pic1, snd0, data_psp, psar]
    offs, o = [], 40
    for p in parts: offs.append(o); o += len(p)
    return b"\0PBP" + struct.pack("<I8I", 0x00010000, *offs) + b"".join(parts)
