"""Lossless zlib packing of the files the game loads through res_load_file (engine/res.c inflates them on load).

Format: b'PZ1\0', u32 raw size (little endian), then a zlib stream (level 9). A file is packed only when that saves at least
5% (MP3s, PNGs and the EBOOT are never touched). Packing is idempotent: packed files are skipped. --unpack restores the raw
files; --check inflates every packed file and compares it with the raw copy in another folder.
Run it LAST on the staging folder, after every other pipeline step (they write raw files, which the game also loads).
Usage: zpack.py <dir> | zpack.py --unpack <dir> | zpack.py --check <packed dir> <raw dir>
"""
import os, struct, sys, zlib
SKIP_EXT = {".mp3", ".png", ".pbp", ".sfo", ".txt", ".log", ".sav", ".raw"}

def files(d):
    for r, _, fs in os.walk(d):
        for f in sorted(fs):
            if os.path.splitext(f)[1].lower() not in SKIP_EXT: yield os.path.join(r, f)

def unpack_bytes(b):
    if b[:4] != b"PZ1\0": return b
    raw = zlib.decompress(b[8:]); assert len(raw) == struct.unpack_from("<I", b, 4)[0]
    return raw

if __name__ == "__main__":
    a = sys.argv[1:]
    if a[0] == "--check":
        n = 0
        for p in files(a[1]):
            q = os.path.join(a[2], os.path.relpath(p, a[1]))
            if unpack_bytes(open(p, "rb").read()) != unpack_bytes(open(q, "rb").read()): sys.exit("DIFFERS " + p)
            n += 1
        print(n, "files identical after inflating")
    elif a[0] == "--unpack":
        for p in files(a[1]):
            b = open(p, "rb").read()
            if b[:4] == b"PZ1\0": open(p, "wb").write(unpack_bytes(b))
    else:
        t0 = t1 = n = 0
        for p in files(a[0]):
            b = open(p, "rb").read()
            if b[:4] == b"PZ1\0": t0 += len(unpack_bytes(b)); t1 += len(b); continue
            z = b"PZ1\0" + struct.pack("<I", len(b)) + zlib.compress(b, 9)
            t0 += len(b)
            if len(z) <= len(b) * 0.95: open(p, "wb").write(z); t1 += len(z); n += 1
            else: t1 += len(b)
        print(f"packed {n} files; loadable data {t0 // 1024} KB -> {t1 // 1024} KB on disk")
