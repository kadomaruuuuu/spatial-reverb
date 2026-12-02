#!/usr/bin/env python3
"""Counts spikes in the energy envelope of IR WAV files (32-bit float, as
spatial_cli writes them), for the wall-side comparison in
docs/known-limitations.md 2.3.

For every file: the energy of left + right (or the one channel) in 1 ms bins;
from 20 ms to 600 ms, each bin over the median of the 21 bins around it.
Prints the largest ratio, the 99th percentile, and how many bins exceed 4
and 10 times their median. Standard library only.

Usage: scripts/count-envelope-spikes.py FILE.wav [FILE.wav ...]
"""

import statistics
import struct
import sys


def read_float_wav(path):
    data = open(path, "rb").read()
    if data[0:4] != b"RIFF" or data[8:12] != b"WAVE":
        raise ValueError(f"{path}: not a WAV file")
    position = 12
    channels = rate = None
    while position + 8 <= len(data):
        tag = data[position:position + 4]
        size = struct.unpack("<I", data[position + 4:position + 8])[0]
        body = data[position + 8:position + 8 + size]
        if tag == b"fmt ":
            format_tag, channels, rate = struct.unpack("<HHI", body[0:8])
            bits = struct.unpack("<H", body[14:16])[0]
            if format_tag != 3 or bits != 32:
                raise ValueError(f"{path}: not 32-bit float")
        elif tag == b"data":
            if channels is None:
                raise ValueError(f"{path}: data before fmt")
            samples = struct.unpack(f"<{size // 4}f", body[: size // 4 * 4])
            return rate, [samples[c::channels] for c in range(channels)]
        position += 8 + size + (size & 1)
    raise ValueError(f"{path}: no data chunk")


def main(paths):
    for path in paths:
        rate, channels = read_float_wav(path)
        energy = [sum(sample * sample for sample in frame) for frame in zip(*channels)]
        per_bin = rate // 1000
        bins = [sum(energy[i:i + per_bin]) for i in range(0, len(energy) - per_bin + 1, per_bin)]
        ratios = []
        for i in range(20, min(600, len(bins) - 10)):
            median = statistics.median(bins[i - 10:i + 11])
            if median > 0.0:
                ratios.append(bins[i] / median)
        if not ratios:
            print(f"{path}: too short")
            continue
        ratios.sort()
        print(f"{path}: largest {ratios[-1]:.1f}x, 99th percentile {ratios[int(0.99 * len(ratios))]:.2f}x, "
              f"bins over 4x {sum(r > 4.0 for r in ratios)}, over 10x {sum(r > 10.0 for r in ratios)}")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        print(__doc__.strip())
        sys.exit(2)
    main(sys.argv[1:])
