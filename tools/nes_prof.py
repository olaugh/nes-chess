#!/usr/bin/env python3
"""Cycle profile of the NES engine on llvm-mos's simulator: runs `mos-sim --profile` on a
sim build and attributes the cycles at each address to the function (ELF symbol) containing
it. With --lines FUNC it lists that function's hottest instructions with their disassembly.
    tools/nes_prof.py nes/build/nesengine.sim [--top 25] [--lines FUNC]
"""
import argparse
import bisect
import os
import subprocess
from collections import defaultdict

MOS = os.path.expanduser("~/sources/llvm-mos-dl/llvm-mos/bin")

ap = argparse.ArgumentParser()
ap.add_argument("image")
ap.add_argument("--top", type=int, default=25)
ap.add_argument("--lines", help="show the hottest instructions of this function")
args = ap.parse_args()

r = subprocess.run([f"{MOS}/mos-sim", "--profile", args.image], capture_output=True, text=True)
cyc = {}
for line in r.stderr.splitlines():
    t = line.split()
    if len(t) == 2:
        try:
            cyc[int(t[0], 16)] = int(t[1])
        except ValueError:
            pass
total = sum(cyc.values())

syms = []  # (address, size, name, global)
for line in subprocess.run([f"{MOS}/llvm-nm", "-S", "--defined-only", "-n", args.image + ".elf"],
                           capture_output=True, text=True).stdout.splitlines():
    t = line.split()
    if len(t) == 4 and t[2] in "tT":
        syms.append((int(t[0], 16), int(t[1], 16), t[3], t[2] in "TW"))
    elif len(t) == 3 and t[1] in "tT":  # assembly label: no size
        syms.append((int(t[0], 16), 0, t[2], t[1] == "T"))
syms.sort()
starts = [s[0] for s in syms]


def owner(a):
    """The function containing address a: a sized (C) symbol, or for assembly the nearest
    global label before it (the routine; local labels inside it are skipped)."""
    i = bisect.bisect_right(starts, a) - 1
    while i >= 0:
        st, size, name, glob = syms[i]
        if size:
            return name if a < st + size else "?"
        if glob:
            return name
        i -= 1
    return "?"


per = defaultdict(int)
for a, c in cyc.items():
    per[owner(a)] += c
print(f"{total} cycles")
for name, c in sorted(per.items(), key=lambda x: -x[1])[:args.top]:
    print(f"{100 * c / total:6.2f}%  {c:12d}  {name}")

if args.lines:
    dis = subprocess.run([f"{MOS}/llvm-objdump", "-d", "--no-show-raw-insn", args.image + ".elf"],
                         capture_output=True, text=True).stdout.splitlines()
    text = {}
    for line in dis:
        t = line.strip().split(":", 1)
        if len(t) == 2:
            try:
                text[int(t[0], 16)] = t[1].strip()
            except ValueError:
                pass
    rows = [(c, a) for a, c in cyc.items() if owner(a) == args.lines]
    print(f"\n{args.lines}: hottest instructions")
    for c, a in sorted(rows, reverse=True)[:40]:
        print(f"{100 * c / total:6.2f}%  {a:04x}  {text.get(a, '')}")
