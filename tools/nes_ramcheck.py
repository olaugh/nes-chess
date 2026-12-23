#!/usr/bin/env python3
"""Fails if the NES build's PRG-RAM data leaves under 320 bytes for the C soft stack, which grows
down from $8000 (the Makefile links with __stack = 0x8000). It takes at most 256 at any search depth
(measured on v12): the recursion is assembly, with its variables in tables by ply."""
import os, subprocess, sys
MOS = os.path.expanduser("~/sources/llvm-mos-dl/llvm-mos/bin")
out = subprocess.run([f"{MOS}/llvm-size", "-A", sys.argv[1]], capture_output=True, text=True).stdout
for line in out.splitlines():
    t = line.split()
    if t and t[0] == ".prg_ram":
        end = int(t[2]) + int(t[1])
        free = 0x8000 - end
        print(f"PRG-RAM data ends at ${end:04X}: {free} bytes for the stack")
        sys.exit(0 if free >= 320 else 1)
sys.exit(1)
