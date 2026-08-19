#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Measure the uPD937's presets, so the voices in src/sound_programs.h can be
# chosen from evidence rather than from guesswork.
#
#   python3 tools/audition_scan.py sweep.wav              # all 110 presets
#   python3 tools/audition_scan.py kit.wav --kit          # the 16 drum slots
#   python3 tools/audition_scan.py sweep.wav --match      # ...and rank them
#
# The input is a recording of an audition ROM that plays every preset in turn
# with a gap between each, captured through scripts/capture-audio.ps1. The gaps
# are what makes this possible: the slots are cut on silence rather than on a
# clock, so a recording made on an emulator running at some other speed still
# slices correctly.
#
# What it measures, and why those:
#
#   - the spectral centroid *in harmonics* rather than in Hz. The audition
#     phrase is an arpeggio, so the fundamental moves; dividing by it is what
#     makes two presets comparable. This is "how bright", and it is the number
#     that separates a lead from a bass.
#   - the odd-harmonic fraction. A square wave has no even harmonics at all and
#     a triangle very nearly none, so this is the number that says "is this
#     shaped like something the NES would have played".
#   - the decay, as the time from the peak to 25% of it. A preset that sustains
#     and one that plucks can have identical spectra and sound nothing alike.
#
# --match then scores every preset against models of the NES voices the port is
# standing in for. Those models are exact: a pulse wave's harmonic amplitudes
# are sin(pi*n*d)/n for duty d, and a triangle's are 1/n^2 over odd n. Nothing
# here can tell you a preset sounds *good* -- it can only say which ones are
# shaped like the thing being replaced, which is a much smaller claim and a
# much better starting point than reading a list of numbers with no names.

import argparse
import struct
import sys
import wave

import numpy as np

# The kit's canonical notes, lowest of each of program 39's sixteen zones --
# least transposed, so fullest sounding.
KIT_NOTES = [36, 39, 43, 45, 49, 52, 56, 62, 65, 67, 69, 71, 73, 81, 87, 96]

# Presets that cost four raw voices a note instead of two, halving the
# channel's polyphony. On channel 2, which has four, they are monophonic.
LAYERED = {2, 6, 8, 31, 33, 44, 45, 64, 67, 88, 105, 109}


def read_wav(path):
    with wave.open(path, "rb") as w:
        if w.getsampwidth() != 2:
            raise SystemExit("%s: expected 16-bit PCM" % path)
        rate = w.getframerate()
        ch = w.getnchannels()
        raw = w.readframes(w.getnframes())
    d = np.frombuffer(raw, dtype="<i2").astype(np.float64)
    if ch > 1:
        d = d.reshape(-1, ch).mean(axis=1)
    return d, rate


def segments(d, rate, floor_db=-55.0, min_len=0.25, min_gap=0.9):
    """Cut on silence. Returns [(start, end)] in samples."""
    win = max(1, int(rate * 0.02))
    n = len(d) // win
    env = np.abs(d[: n * win].reshape(n, win)).max(axis=1)
    ref = max(env.max(), 1.0)
    loud = 20 * np.log10(np.maximum(env, 1e-9) / ref) > floor_db

    out = []
    i = 0
    while i < n:
        if not loud[i]:
            i += 1
            continue
        j = i
        gap = 0
        while j < n:
            if loud[j]:
                gap = 0
            else:
                gap += 1
                if gap * 0.02 >= min_gap:
                    break
            j += 1
        end = j - gap
        if (end - i) * 0.02 >= min_len:
            out.append((i * win, end * win))
        i = j
    return out


def features(seg, rate):
    """Harmonic shape and decay of one slot."""
    if len(seg) < rate // 20:
        return None

    # Fundamental from the autocorrelation of the loudest half second.
    peak = int(np.argmax(np.abs(seg)))
    core = seg[peak: peak + rate // 2]
    if len(core) < rate // 10:
        core = seg[: rate // 2]
    core = core - core.mean()
    if not np.any(core):
        return None

    # Fundamental by autocorrelation, with the octave error guarded against.
    #
    # Taking the single highest peak is not enough: a bright preset correlates
    # hardest with itself one *harmonic* period away, and the estimate lands an
    # octave or three high. When it does, it lands exactly on the search bound,
    # which is how the failure was spotted -- five presets all reporting the
    # limit to four significant figures is not a measurement. So among the
    # peaks that are nearly as strong as the best, take the one at the longest
    # lag, which is the lowest frequency that still explains the waveform.
    ac = np.correlate(core, core, mode="full")[len(core) - 1:]
    if ac[0] > 0:
        ac = ac / ac[0]
    lo, hi = int(rate / 1200.0), int(rate / 55.0)
    hi = min(hi, len(ac) - 1)
    f0 = 0.0
    if hi > lo + 2:
        band = ac[lo:hi]
        peaks = [k for k in range(1, len(band) - 1)
                 if band[k] >= band[k - 1] and band[k] > band[k + 1]]
        if peaks:
            best = max(band[k] for k in peaks)
            if best > 0.15:
                lag = lo + max(k for k in peaks if band[k] >= 0.85 * best)
                if lag:
                    f0 = rate / lag

    w = np.hanning(len(core))
    spec = np.abs(np.fft.rfft(core * w))
    freqs = np.fft.rfftfreq(len(core), 1.0 / rate)

    total = spec.sum()
    centroid_hz = float((spec * freqs).sum() / total) if total else 0.0

    # Harmonic amplitudes, by peak-picking in a narrow band around each.
    harms = np.zeros(16)
    if f0 > 20:
        for k in range(1, 17):
            f = f0 * k
            if f >= rate / 2:
                break
            band = (freqs > f * 0.94) & (freqs < f * 1.06)
            if band.any():
                harms[k - 1] = spec[band].max()
    hsum = harms.sum()
    odd = harms[0::2].sum() / hsum if hsum else 0.0

    # Decay: peak to a quarter of it, in seconds.
    env = np.abs(seg)
    k = max(1, int(rate * 0.01))
    env = np.convolve(env, np.ones(k) / k, mode="same")
    pk = env.max()
    after = env[int(np.argmax(env)):]
    below = np.where(after < pk * 0.25)[0]
    decay = float(below[0] / rate) if len(below) else float(len(after) / rate)

    return {
        "f0": f0,
        "centroid_hz": centroid_hz,
        "centroid_harm": centroid_hz / f0 if f0 > 20 else 0.0,
        "odd": odd,
        "decay": decay,
        "rms": float(np.sqrt((seg ** 2).mean())),
        "harms": harms / hsum if hsum else harms,
    }


def nes_models():
    """Harmonic amplitude profiles of the voices being stood in for.

    A pulse of duty d has |sin(pi n d) / n| at harmonic n; a triangle has
    1/n^2 over odd n and nothing over even. These are the shapes, normalised.
    """
    n = np.arange(1, 17)
    out = {}
    for name, duty in (("pulse 12.5%", 0.125), ("pulse 25%", 0.25),
                       ("pulse 50% (square)", 0.5)):
        a = np.abs(np.sin(np.pi * n * duty) / n)
        out[name] = a / a.sum()
    tri = np.where(n % 2 == 1, 1.0 / n ** 2, 0.0)
    out["triangle"] = tri / tri.sum()
    return out


def match_score(harms, model):
    """Cosine distance between two harmonic profiles, 0 = identical."""
    a, b = np.asarray(harms), np.asarray(model)
    na, nb = np.linalg.norm(a), np.linalg.norm(b)
    if na == 0 or nb == 0:
        return 1.0
    return 1.0 - float(a.dot(b) / (na * nb))


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("wav")
    ap.add_argument("--kit", action="store_true",
                    help="the 16 drum slots of program 39, not the 110 presets")
    ap.add_argument("--match", action="store_true",
                    help="rank presets against the NES voice models")
    ap.add_argument("--floor", type=float, default=-50.0,
                    help="silence threshold in dB below peak (default -50)")
    ap.add_argument("--gap", type=float, default=1.5,
                    help="silence that ends a slot in seconds (default 1.5); "
                         "the phrase has rests in it, so this must be longer "
                         "than a rest and shorter than the dwell between "
                         "presets")
    ap.add_argument("--skip", type=int, default=0,
                    help="segments to drop from the front (boot noise)")
    args = ap.parse_args()

    d, rate = read_wav(args.wav)
    segs = segments(d, rate, floor_db=args.floor, min_gap=args.gap)[args.skip:]
    expect = 16 if args.kit else 110

    print("%s: %.1f s at %d Hz, %d segment(s) found, %d expected"
          % (args.wav, len(d) / rate, rate, len(segs), expect))
    if len(segs) != expect:
        print("  NOTE: the count does not match, so slot numbering below is a")
        print("  guess. Adjust --floor or --skip until it does.")

    rows = []
    for i, (a, b) in enumerate(segs):
        f = features(d[a:b], rate)
        if f is None:
            continue
        f["slot"] = i
        f["t"] = a / rate
        rows.append(f)

    if args.kit:
        print("\nslot note zone  f0(Hz)  centroid(Hz)  decay(s)   level")
        for f in rows:
            i = f["slot"]
            note = KIT_NOTES[i] if i < len(KIT_NOTES) else -1
            print("  %2d  %3d   %X   %7.1f  %11.1f  %8.3f  %6.0f"
                  % (i, note, i, f["f0"], f["centroid_hz"], f["decay"],
                     f["rms"]))
        print("\nordered by brightness, which is how a noise-period table wants")
        print("to be built -- shortest NES periods onto the brightest slots:")
        for f in sorted(rows, key=lambda r: -r["centroid_hz"]):
            i = f["slot"]
            note = KIT_NOTES[i] if i < len(KIT_NOTES) else -1
            print("  note %3d  zone %X  centroid %8.1f Hz  decay %.3f s"
                  % (note, i, f["centroid_hz"], f["decay"]))
        return 0

    print("\nprog  f0(Hz)  bright(xf0)  odd%%  decay(s)  level  layered")
    for f in rows:
        p = f["slot"]
        print("  %3d  %7.1f  %10.2f  %4.0f  %8.3f  %5.0f  %s"
              % (p, f["f0"], f["centroid_harm"], f["odd"] * 100, f["decay"],
                 f["rms"], "YES" if p in LAYERED else ""))

    if args.match:
        models = nes_models()
        print("\nClosest presets by harmonic shape. This says 'shaped like',")
        print("not 'sounds good' -- listen before believing any of it.")
        for name, model in models.items():
            scored = [(match_score(f["harms"], model), f) for f in rows]
            scored.sort(key=lambda t: t[0])
            print("\n  %s" % name)
            shown = 0
            for score, f in scored:
                p = f["slot"]
                if p in LAYERED:
                    continue          # halves polyphony; not for a music channel
                print("    prog %3d  distance %.3f  bright %.2f  odd %3.0f%%  "
                      "decay %.2fs" % (p, score, f["centroid_harm"],
                                       f["odd"] * 100, f["decay"]))
                shown += 1
                if shown == 8:
                    break
    return 0


if __name__ == "__main__":
    sys.exit(main())
