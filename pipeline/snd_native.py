"""Re-encode the sound effects at their original rate (PSN2): the WAVs are all 22.05 kHz, and the port had stored them upsampled
to 44.1 kHz (linear), doubling their size and RAM for nothing. The engine mixer resamples with linear interpolation, which
reproduces that upsampling. Each new file is checked against the old .psnd (resampled back, compared) before it replaces it.

PSN2 layout (little endian): char[4] 'PSN2'; u32 frames; u32 rate; s16 pcm[frames] (mono)
Usage: snd_native.py <wav dir> <psnd dir> [--write]
"""
import os, sys, struct
import numpy as np
from snd2psp import load_wav

def main(wavdir, snddir, write):
    total_old = total_new = 0
    for f in sorted(os.listdir(snddir)):
        if not f.endswith(".psnd") or f.startswith("music"): continue
        name = f[:-5]; wav = os.path.join(wavdir, name + ".wav")
        old = open(os.path.join(snddir, f), "rb").read()
        if old[:4] != b"PSND": print("skip (not PSND)", f); continue
        if not os.path.exists(wav): print("skip (no wav)", f); continue
        a, rate = load_wav(wav)
        prev = np.frombuffer(old[8:], "<i2").astype(np.float32) / 32767
        n = int(round(len(a) * 44100 / rate))
        up = np.interp(np.linspace(0, len(a) - 1, n), np.arange(len(a)), a)
        m = min(len(up), len(prev))
        gain = float(np.dot(prev[:m], up[:m]) / max(np.dot(up[:m], up[:m]), 1e-9))
        err = float(np.max(np.abs(prev[:m] - up[:m] * gain))) if m else 0
        pcm = np.clip(a * gain * 32767, -32768, 32767).astype("<i2")
        new = b"PSN2" + struct.pack("<II", len(pcm), rate) + pcm.tobytes()
        ok = len(prev) == n and err < 0.002
        print(f"{name:22s} {rate} Hz gain {gain:.3f} maxerr {err:.5f} {len(old)//1024:5d} KB -> {len(new)//1024:4d} KB {'OK' if ok else 'MISMATCH'}")
        if ok:
            total_old += len(old); total_new += len(new)
            if write: open(os.path.join(snddir, f), "wb").write(new)
    print(f"total {total_old//1024} KB -> {total_new//1024} KB")

if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2], "--write" in sys.argv)

def rebuild(wav, out):
    """From scratch (rebuild kit): replay the original chain in memory, snd2psp at 44.1 kHz (gain 1) -> PSND, then the PSN2
    re-encode above with its fitted gain. Reproduces the shipped .psnd byte for byte."""
    import tempfile
    from snd2psp import convert
    fd, tmp = tempfile.mkstemp(suffix=".psnd"); os.close(fd)
    try:
        convert(wav, tmp); old = open(tmp, "rb").read()
    finally:
        os.remove(tmp)
    a, rate = load_wav(wav)
    prev = np.frombuffer(old[8:], "<i2").astype(np.float32) / 32767
    n = int(round(len(a) * 44100 / rate))
    up = np.interp(np.linspace(0, len(a) - 1, n), np.arange(len(a)), a)
    m = min(len(up), len(prev))
    gain = float(np.dot(prev[:m], up[:m]) / max(np.dot(up[:m], up[:m]), 1e-9))
    pcm = np.clip(a * gain * 32767, -32768, 32767).astype("<i2")
    open(out, "wb").write(b"PSN2" + struct.pack("<II", len(pcm), rate) + pcm.tobytes())
