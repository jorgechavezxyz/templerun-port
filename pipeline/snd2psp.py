"""WAV -> PSP sound (.psnd): mono, 16-bit, 44.1 kHz (the engine mixer's native rate).

File layout (little endian): char[4] 'PSND'; u32 frames; s16 pcm[frames]
Handles 8/16/24/32-bit PCM WAVs of any rate and channel count (linear resampling).
Usage: snd2psp.py in.wav out.psnd [--gain 1.0]
"""
import argparse, struct, wave
import numpy as np

RATE = 44100

def load_wav(path):
    with wave.open(path, "rb") as w:
        ch, width, rate, n = w.getnchannels(), w.getsampwidth(), w.getframerate(), w.getnframes()
        raw = w.readframes(n)
    if width == 1:
        a = (np.frombuffer(raw, np.uint8).astype(np.float32) - 128) / 128
    elif width == 2:
        a = np.frombuffer(raw, "<i2").astype(np.float32) / 32768
    elif width == 3:
        b = np.frombuffer(raw, np.uint8).reshape(-1, 3)
        a = ((b[:, 0].astype(np.int32) | (b[:, 1].astype(np.int32) << 8) | (b[:, 2].astype(np.int32) << 16)) << 8 >> 8) / 8388608.0
    else:
        a = np.frombuffer(raw, "<i4").astype(np.float32) / 2147483648.0
    return a.reshape(-1, ch).mean(axis=1), rate

def convert(src, dst, gain=1.0):
    a, rate = load_wav(src)
    if rate != RATE and len(a) > 1:
        n = int(round(len(a) * RATE / rate))
        a = np.interp(np.linspace(0, len(a) - 1, n), np.arange(len(a)), a)
    pcm = np.clip(a * gain * 32767, -32768, 32767).astype("<i2")
    with open(dst, "wb") as f:
        f.write(b"PSND" + struct.pack("<I", len(pcm)))
        f.write(pcm.tobytes())
    return len(pcm), rate

if __name__ == "__main__":
    ap = argparse.ArgumentParser()
    ap.add_argument("src"); ap.add_argument("dst"); ap.add_argument("--gain", type=float, default=1.0)
    a = ap.parse_args()
    print(convert(a.src, a.dst, a.gain))
