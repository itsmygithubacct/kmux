#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Write src/utf8_table.h: the code points that are not one column wide.

usage: utf8_table.py WIDTH_DUMP TMUX_UTF8_C >src/utf8_table.h

WIDTH_DUMP is the output of tools/width_dump.c on the reference system. TMUX_UTF8_C is
tmux's utf8.c, for the few code points where tmux does not follow the C library.
"""
import re
import sys


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__.strip())
    widths = bytearray([1]) * 0x110000
    for line in open(sys.argv[1]):
        if line.startswith("#"):
            continue
        first, last, width = line.split()
        for c in range(int(first, 16), int(last, 16) + 1):
            # tmux: unknown to the C library means 1, and C1 controls take no room.
            w = int(width)
            widths[c] = w if w >= 0 else 0 if 0x80 <= c <= 0x9F else 1
    for c, w in re.findall(r"\.wc = 0x([0-9A-F]+), \.width = (\d)", open(sys.argv[2]).read()):
        widths[int(c, 16)] = int(w)

    print("/* SPDX-License-Identifier: MIT */")
    print("/* Made by tools/utf8_table.py. Do not edit. */")
    for width, name in ((0, "zero_width"), (2, "double_width")):
        ranges, start = [], None
        for c in range(0x80, 0x110001):
            inside = c < 0x110000 and widths[c] == width
            if inside and start is None:
                start = c
            elif not inside and start is not None:
                ranges.append((start, c - 1))
                start = None
        print(f"static const KmRange {name}[] = {{")
        for i in range(0, len(ranges), 5):
            print("    " + " ".join(f"{{0x{a:X},0x{b:X}}}," for a, b in ranges[i:i + 5]))
        print("};")


main()
