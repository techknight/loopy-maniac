#!/usr/bin/env python3
#
# Copyright (C) 2026 Derek Quenneville
#
# This program is free software: you can redistribute it and/or modify it
# under the terms of the GNU General Public License as published by the Free
# Software Foundation, either version 2 of the License, or (at your option)
# any later version. This program is distributed WITHOUT ANY WARRANTY.
#
# Compare a recording of this port against a recording of the NES original.
#
#   python3 tools/compare_audio.py port-intro.wav nes-intro.wav
#
# Be clear about what this is for, because it is easy to expect too much of it.
# The notes are not in question: src/sound.c is a transcription of the same
# driver ScummVM runs, check-midi.sh proves the events are well formed, and
# compare_wire.py proves they survive the trip to the synth. What none of that
# can say is whether the result plays at the right *speed*, and that is what
# this measures.
#
# It measures it by timing the music between silences, which sounds crude and
# is in fact the only thing here that works. Two more sophisticated approaches
# were tried and abandoned, and they are worth recording so nobody spends the
# afternoon again:
#
#   - correlating onset envelopes at a range of tempo ratios. The two
#     recordings share a rhythm but nothing else -- one is a NES APU, the other
#     a Casio wavetable synth with slow attacks on some presets -- and the
#     correlation peaked at 0.08, which is noise. It confidently reported a
#     tempo ratio of 0.995 where the truth was 1.075.
#   - comparing onset rates. Better behaved, but the detector found 345 onsets
#     in one recording and 329 in the other, and the median inter-onset
#     interval disagreed with the onset rate about which direction the error
#     even ran.
#
# The span between the first and last sound has none of those problems. On the
# intro it gives 66.54 s for the NES against 66.48 s computed from the port's
# own song data -- agreement to a sixteenth of a second -- and it is what
# established that the port's tempo model is right.
#
# The onset count is still reported, not as a tempo measure but as a check that
# the two recordings are the same passage at all. If one has half the events of
# the other, the timing comparison is meaningless and it will say so.
#
# What this cannot do is tell you an instrument is right. Nothing can, from a
# recording of a different synth. Use tools/audition_scan.py to narrow the
# choice, then listen -- and listen on a console, because an emulator recording
# carries the emulator's speed rather than the hardware's.

import argparse
import sys
import wave

import numpy as np

FRAME_HZ = 100.0
FFT_SIZE = 1024


def read_wav(path):
    with wave.open(path, "rb") as w:
        if w.getsampwidth() != 2:
            raise SystemExit("%s: expected 16-bit PCM" % path)
        rate, ch = w.getframerate(), w.getnchannels()
        raw = w.readframes(w.getnframes())
    d = np.frombuffer(raw, dtype="<i2").astype(np.float64)
    if ch > 1:
        d = d.reshape(-1, ch).mean(axis=1)
    if d.size:
        d /= max(np.abs(d).max(), 1.0)
    return d, rate


def music_span(d, rate, floor_db=-55.0, gap_s=1.5):
    """The longest stretch of sound, with short gaps bridged.

    Returns (start_s, end_s). Music is full of rests, so a run of quiet frames
    only ends the span once it lasts longer than a rest plausibly would.
    """
    win = max(1, int(rate * 0.02))
    n = len(d) // win
    if n < 4:
        raise SystemExit("recording too short")
    env = np.abs(d[: n * win].reshape(n, win)).max(axis=1)
    ref = max(env.max(), 1e-9)
    loud = 20 * np.log10(np.maximum(env, 1e-12) / ref) > floor_db

    bridge = int(gap_s / 0.02)
    best = (0, 0)
    i = 0
    while i < n:
        if not loud[i]:
            i += 1
            continue
        j, gap = i, 0
        last = i
        while j < n:
            if loud[j]:
                gap = 0
                last = j
            else:
                gap += 1
                if gap > bridge:
                    break
            j += 1
        if last - i > best[1] - best[0]:
            best = (i, last)
        i = j
    return best[0] * 0.02, best[1] * 0.02


def onset_count(d, rate):
    """How many note starts, roughly. A sanity check, not a measurement."""
    hop = max(1, int(round(rate / FRAME_HZ)))
    n = (len(d) - FFT_SIZE) // hop
    if n < 4:
        return 0
    win = np.hanning(FFT_SIZE)
    prev = None
    env = np.zeros(n)
    for i in range(n):
        mag = np.abs(np.fft.rfft(d[i * hop: i * hop + FFT_SIZE] * win))
        mag = np.log1p(mag * 100.0)
        if prev is not None:
            env[i] = np.maximum(mag - prev, 0).sum()
        prev = mag
    if env.max() > 0:
        env /= env.max()
    thr = env.mean() + env.std()
    count, last = 0, -99
    for i in range(1, len(env) - 1):
        if env[i] > thr and env[i] >= env[i - 1] and env[i] > env[i + 1]:
            if i - last > 4:
                count += 1
                last = i
    return count


def ltas(d, rate, bands=24, lo=60.0, hi=8000.0):
    """Long-term average spectrum, in octave-ish bands, normalised.

    Two recordings of the same music on different synths have nothing
    comparable frame by frame, but averaged over a whole piece the tonal
    balance is comparable: how much of the energy is low, middle and high is a
    property of the voices, not of the moment. This is the number that says
    whether a set of presets sits where the NES's channels sat.
    """
    n = 4096
    hop = n // 2
    if len(d) < n * 4:
        return None
    win = np.hanning(n)
    acc = np.zeros(n // 2 + 1)
    frames = 0
    for i in range(0, len(d) - n, hop):
        acc += np.abs(np.fft.rfft(d[i:i + n] * win))
        frames += 1
    if not frames:
        return None
    acc /= frames
    freqs = np.fft.rfftfreq(n, 1.0 / rate)
    edges = np.geomspace(lo, hi, bands + 1)
    out = np.zeros(bands)
    for b in range(bands):
        sel = (freqs >= edges[b]) & (freqs < edges[b + 1])
        if sel.any():
            out[b] = acc[sel].mean()
    s = out.sum()
    return out / s if s else out


def describe(label, path, floor):
    d, rate = read_wav(path)
    a, b = music_span(d, rate, floor_db=floor)
    span = b - a
    seg = d[int(a * rate): int(b * rate)]
    n = onset_count(seg, rate)
    print("%-10s %s" % (label + ":", path))
    print("           %.2f s recorded, music from %.2f s to %.2f s = %.2f s"
          % (len(d) / rate, a, b, span))
    print("           %d onsets, %.2f a second" % (n, n / span if span else 0))
    return span, n, ltas(seg, rate)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("port", help="a recording of this port")
    ap.add_argument("reference", help="a recording of the NES original")
    ap.add_argument("--floor", type=float, default=-55.0,
                    help="silence threshold in dB below peak (default -55)")
    args = ap.parse_args()

    span_p, n_p, lt_p = describe("port", args.port, args.floor)
    span_r, n_r, lt_r = describe("reference", args.reference, args.floor)

    if span_r <= 0 or span_p <= 0:
        print("\nFAIL: no music found in one of them; try --floor")
        return 1

    ratio = span_p / span_r
    print("\nThe port's music runs %.2f s against the original's %.2f s: "
          "%.1f%% %s." % (span_p, span_r, abs(ratio - 1) * 100,
                          "slower" if ratio > 1 else "faster"))

    if lt_p is not None and lt_r is not None:
        den = float(np.linalg.norm(lt_p) * np.linalg.norm(lt_r))
        dist = 1.0 - float(lt_p.dot(lt_r)) / den if den else 1.0
        edges = np.geomspace(60.0, 8000.0, len(lt_p) + 1)
        cp = float((lt_p * edges[:-1]).sum() / lt_p.sum())
        cr = float((lt_r * edges[:-1]).sum() / lt_r.sum())
        print("\nTonal balance over the whole passage:")
        print("  spectral distance %.4f  (0 = identical balance)" % dist)
        print("  centre of energy: port %.0f Hz, original %.0f Hz, so the port"
              " is %s" % (cp, cr, "brighter" if cp > cr else "darker"))
        print("  This is the number that moves when the presets in")
        print("  src/sound_programs.h change. See tools/audition_scan.py.")

    print("\nAn emulator recording carries the emulator's speed, not the")
    print("console's -- LoopyMSE runs about 7.5% slow. A tempo verdict is")
    print("only worth having from a console capture. See ref/audio/README.md.")

    # Last, and after everything has been printed, because a passage mismatch
    # invalidates the timing but not the tonal balance, and the tonal balance is
    # what someone choosing presets came here for.
    if n_r and abs(n_p - n_r) > 0.25 * n_r:
        print("\nWARNING: %d onsets against %d. That is too big a difference "
              "for these" % (n_p, n_r))
        print("to be the same passage, so the timing above compares two")
        print("different things. Check what each recording contains.")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
