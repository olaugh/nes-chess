#!/usr/bin/env python3
"""After linking the cartridge: a bank for every set of piece-square tables (king_tables.py), each a copy
of bank 0 (the other tables and the code beside them) with its own pst_page. Bank KING_BANK + s holds set s.
    tools/nes_banks.py ROM.nes WEIGHTS.h"""
import os
import re
import subprocess
import sys

from king_tables import Kings, pst_page

NM = os.path.expanduser("~/sources/llvm-mos-dl/llvm-mos/bin/llvm-nm")
BANK, HEAD = 8192, 16
rom, src = sys.argv[1:3]
pst = [tuple(map(int, m)) for m in re.findall(r"\{(-?\d+), (-?\d+)\}", open(src).read())][:384]
first = int(re.search(r"#define KING_BANK (\d+)", open(os.path.join(os.path.dirname(os.path.abspath(src)), "engine.c")).read())[1])
at = next(int(l.split()[0], 16) for l in subprocess.run([NM, rom + ".elf"], capture_output=True, text=True).stdout.splitlines()
          if l.split()[-1] == "pst_page") & 0x1fff
b = bytearray(open(rom, "rb").read())
sets = Kings(src, pst).all()
assert first + len(sets) <= b[4] * 2 - 3, "no room below the fixed banks"
bank0 = bytes(b[HEAD:HEAD + BANK])
for s, rows in enumerate(sets):
    t = bytes(x for r in rows for x in pst_page(r))
    o = HEAD + (first + s) * BANK
    assert len(set(b[o:o + BANK])) == 1, f"bank {first + s} is in use"
    assert s or bank0[at:at + len(t)] == t, "bank 0 does not hold set 0"
    b[o:o + BANK] = bank0[:at] + t + bank0[at + len(t):]
open(rom, "wb").write(b)
print(f"{len(sets)} table sets in banks {first} to {first + len(sets) - 1} of {b[4] * 2}")
