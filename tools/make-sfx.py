#!/usr/bin/env python3
# GoldenNote - Synthesizes the menu's sounds.
# Copyright (C) 2026 GoldenNote contributors
# SPDX-License-Identifier: GPL-3.0-or-later
"""make-sfx.py [OUT_DIR]   (default: assets/audio/sfx/glass)

Every menu sound is computed here from sine waves: no recordings, no samples and no
generated audio from elsewhere. Needs only Python, and gives the same files every time.
All pitches come from D major pentatonic, so sounds that overlap stay in tune.
Levels follow docs/SOUND.md.
"""

import array
import math
import sys
import wave
from pathlib import Path

RATE = 48000
ROOT = Path(__file__).resolve().parent.parent
SEMITONES = {"D": 2, "Eb": 3, "E": 4, "F#": 6, "A": 9, "B": 11}

# Partials as (frequency ratio, level, decay relative to the note's).
BELL = ((1.0, 1.0, 1.0), (2.0, 0.32, 0.6), (3.01, 0.16, 0.35), (5.42, 0.07, 0.16))
MALLET = ((1.0, 1.0, 1.0), (3.98, 0.22, 0.22), (9.1, 0.06, 0.08))
SOFT = ((1.0, 1.0, 1.0), (2.0, 0.12, 0.5))


def hz(note):
    name, octave = note[:-1], int(note[-1])
    return 440.0 * 2 ** ((SEMITONES[name] - 9) / 12 + octave - 4)


# cue: (seconds, channels, RMS dBFS of the whole file, highest peak dBFS,
#       notes as (start s, pitch, level, decay s, pan -1..1, partials))
CUES = {
    "focus_01": (0.050, 1, -37.7, -19, [(0, "A5", 1, 0.012, 0, SOFT)]),
    "focus_02": (0.050, 1, -37.7, -19, [(0, "B5", 1, 0.012, 0, SOFT)]),
    "slider_01": (0.060, 1, -34.6, -19, [(0, "D6", 1, 0.016, 0, SOFT)]),
    "slider_02": (0.060, 1, -34.6, -19, [(0, "E6", 1, 0.016, 0, SOFT)]),
    "slider_03": (0.060, 1, -34.6, -19, [(0, "F#6", 1, 0.016, 0, SOFT)]),
    "toggle_01": (0.055, 1, -33.8, -12, [(0, "A5", 0.7, 0.008, 0, MALLET), (0.016, "D6", 1, 0.011, 0, MALLET)]),
    "toggle_02": (0.055, 1, -33.8, -12, [(0, "B5", 0.7, 0.008, 0, MALLET), (0.016, "E6", 1, 0.011, 0, MALLET)]),
    "toggle_03": (0.055, 1, -33.8, -12, [(0, "D6", 0.7, 0.008, 0, MALLET), (0.016, "F#6", 1, 0.011, 0, MALLET)]),
    "tab_01": (0.220, 1, -30.5, -12, [(0, "E5", 0.7, 0.04, 0, MALLET), (0.05, "A5", 1, 0.055, 0, MALLET)]),
    "select_01": (0.200, 1, -28.5, -12, [(0, "D5", 0.8, 0.05, 0, MALLET), (0.028, "A5", 1, 0.055, 0, BELL)]),
    "back_01": (0.200, 1, -28.9, -12, [(0, "A5", 0.7, 0.035, 0, MALLET), (0.035, "D5", 1, 0.055, 0, MALLET)]),
    "error_01": (0.280, 1, -31.0, -12, [(0, "D4", 1, 0.035, 0, SOFT), (0, "Eb4", 0.55, 0.035, 0, SOFT),
                                       (0.105, "D4", 0.9, 0.05, 0, SOFT), (0.105, "Eb4", 0.5, 0.05, 0, SOFT)]),
    "modal_open_01": (0.350, 1, -31.1, -12, [(0, "A4", 0.7, 0.07, 0, MALLET), (0.06, "E5", 1, 0.085, 0, BELL)]),
    "modal_close_01": (0.310, 1, -31.3, -12, [(0, "E5", 0.8, 0.05, 0, BELL), (0.06, "A4", 1, 0.07, 0, MALLET)]),
    "open_01": (0.450, 2, -30.6, -12, [(0, "D5", 0.8, 0.09, -0.4, MALLET), (0.055, "A5", 0.9, 0.1, 0.1, BELL),
                                      (0.11, "D6", 0.8, 0.11, 0.5, BELL)]),
    "notify_01": (0.755, 2, -31.0, -12, [(0, "F#5", 0.9, 0.16, -0.35, BELL), (0.12, "B5", 1, 0.2, 0.35, BELL)]),
    "saved_01": (0.800, 2, -30.1, -12, [(0, "A5", 0.8, 0.15, -0.3, BELL), (0.09, "D6", 1, 0.21, 0.3, BELL),
                                       (0.09, "D5", 0.4, 0.2, 0, SOFT)]),
    "resume_01": (1.000, 2, -26.5, -8, [(0, "D5", 0.8, 0.2, -0.5, BELL), (0.08, "F#5", 0.8, 0.22, 0, BELL),
                                      (0.16, "A5", 1, 0.26, 0.5, BELL), (0, "D4", 0.5, 0.25, 0, SOFT)]),
    "launch_01": (1.280, 2, -26.0, -6, [(0, "D4", 0.9, 0.3, 0, MALLET), (0.05, "A4", 0.7, 0.22, -0.5, BELL),
                                       (0.10, "D5", 0.7, 0.24, 0.4, BELL), (0.15, "F#5", 0.7, 0.26, -0.3, BELL),
                                       (0.20, "A5", 0.8, 0.28, 0.5, BELL), (0.27, "D6", 1, 0.32, 0, BELL)]),
    "welcome_01": (1.345, 2, -26.0, -6, [(0, "D4", 1, 0.4, 0, SOFT), (0, "A4", 0.7, 0.36, -0.4, BELL),
                                        (0.07, "D5", 0.7, 0.36, 0.4, BELL), (0.14, "F#5", 0.8, 0.36, -0.2, BELL),
                                        (0.30, "A5", 0.8, 0.34, 0.3, BELL), (0.30, "D6", 0.7, 0.32, -0.3, BELL)]),
}


def render(seconds, channels, notes):
    count = round(seconds * RATE)
    out = [[0.0] * count for _ in range(channels)]
    for start, pitch, level, decay, pan, partials in notes:
        first = round(start * RATE)
        angle = (pan + 1) * math.pi / 4
        gains = (math.cos(angle), math.sin(angle)) if channels == 2 else (1.0,)
        for ratio, part, relative in partials:
            step = 2 * math.pi * hz(pitch) * ratio / RATE
            fall = math.exp(-1 / (decay * relative * RATE))
            size = level * part
            for i in range(count - first):
                attack = min(1.0, (i + 1) / (0.002 * RATE))
                value = size * attack * math.sin(step * i)
                size *= fall
                for channel, gain in enumerate(gains):
                    out[channel][first + i] += value * gain
    # The last quarter fades to silence, so nothing ends in a click.
    fade = count // 4
    for channel in out:
        for i in range(fade):
            channel[count - 1 - i] *= (i / fade) ** 2
    return out


def write(path, seconds, channels, rms_db, peak_db, notes):
    audio = render(seconds, channels, notes)
    peak = max(abs(v) for channel in audio for v in channel)
    rms = math.sqrt(sum(v * v for channel in audio for v in channel) / (channels * len(audio[0])))
    gain = min(10 ** (rms_db / 20) / rms, 10 ** ((peak_db - 0.1) / 20) / peak)
    pcm = array.array("h", (round(v * gain * 32767) for frame in zip(*audio) for v in frame))
    if sys.byteorder == "big":
        pcm.byteswap()
    with wave.open(str(path), "wb") as w:
        w.setnchannels(channels)
        w.setsampwidth(2)
        w.setframerate(RATE)
        w.writeframes(pcm.tobytes())
    print(f"{path.name}: {seconds * 1000:.0f} ms, RMS {20 * math.log10(rms * gain):.1f}, "
          f"peak {20 * math.log10(peak * gain):.1f} dBFS")


def main():
    out = Path(sys.argv[1]) if len(sys.argv) > 1 else ROOT / "assets/audio/sfx/glass"
    out.mkdir(parents=True, exist_ok=True)
    for name, cue in CUES.items():
        write(out / f"{name}.wav", *cue)


if __name__ == "__main__":
    main()
