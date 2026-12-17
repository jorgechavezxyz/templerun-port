"""Convert all playable characters from the 1.6.x Unity data to psp/runner/chars/<id>/ (pskn + panm clips + texture).
Usage: chars2psp.py <1.6.x Data dir> <out dir> [character ids...]   (default: all)
Rig index (see skin2psp.py --list): guy 12, girl 9, bigb 1, china 10, indi 2, conq 0, football 8."""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import skin2psp

CHARS = [("guy", 12), ("girl", 9), ("bigb", 1), ("china", 10), ("indi", 2), ("conq", 0), ("football", 8)]
CLIPS = ["Run", "Jump", "Slide Start", "Slide Loop", "Stumble"]

if __name__ == "__main__":
    data, out, only = sys.argv[1], sys.argv[2], set(sys.argv[3:])
    for cid, idx in CHARS:
        if only and cid not in only: continue
        d = os.path.join(out, cid)
        print(cid, skin2psp.export(data, idx, d, CLIPS, 30, 128))
