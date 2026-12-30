#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Make a short non-musical, low-level PCM test burst for the guest's afplay."""
import argparse
from pathlib import Path
import random
import struct
import wave


def make_sample(output):
    rate = 48000
    frames = rate // 2
    rng = random.Random(42)
    samples = bytearray()
    for frame in range(frames):
        # Peak below -42 dBFS, with a 10 ms ramp at both ends.
        level = min(1, frame / 480, (frames - 1 - frame) / 480)
        left, right = (int(level * rng.randint(-208, 208)) for _ in range(2))
        samples.extend(struct.pack('<hh', left, right))
    with wave.open(output, 'wb') as pcm:
        pcm.setnchannels(2)
        pcm.setsampwidth(2)
        pcm.setframerate(rate)
        pcm.writeframes(samples)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    with args.output.open('xb') as dest:
        make_sample(dest)
