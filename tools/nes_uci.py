#!/usr/bin/env python3
"""UCI wrapper around the NES chess cartridge (nes/build/neschess.nes), emulated headless
with cynes, so tools/match.py can play it. Run with build/nesenv/bin/python.

    nes_uci.py [--rom nes/build/neschess.nes] [--frames 600]

The cartridge's harness mailbox (see nes/nes_main.c) gets the position as UCI text and a
thinking time in frames (60 per second of NES time); the wrapper runs the emulator until the
cartridge answers. Wall-clock time is irrelevant: give it a huge clock in match.py
(--untimed2 when it is the second engine).
"""
import argparse
import os
import random
import sys

from cynes import NES

# Mailbox layout (packed; llvm-mos does not pad): cmd, depth, movetime(2), frames_used(2),
# score(2), nodes(4), best[6], text[TEXT_MAX], moves
OFF_CMD, OFF_DEPTH, OFF_TIME, OFF_USED, OFF_SCORE, OFF_NODES, OFF_BEST, OFF_TEXT = 0, 1, 2, 4, 6, 8, 12, 18


START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq"
_helper = None


def shorten(position):
    """A long game no longer fits the mailbox: send the position before the last 100 moves
    as FEN (from the host build of the same engine) plus those moves, which is all the
    repetition and fifty-move checks look at."""
    global _helper
    import subprocess
    if _helper is None:
        here = os.path.dirname(os.path.abspath(__file__))
        _helper = subprocess.Popen([os.path.join(here, "..", "nes", "build", "nesengine")], stdin=subprocess.PIPE,
                                   stdout=subprocess.PIPE, text=True, bufsize=1)
    head, _, moves = position.partition(" moves ")
    moves = moves.split()
    keep = moves[-100:]
    _helper.stdin.write(f"position {head} moves {' '.join(moves[:-100])}\nfen\n")
    _helper.stdin.flush()
    while True:
        line = _helper.stdout.readline()
        if line.startswith("fen "):
            return f"fen {line[4:].strip()} moves {' '.join(keep)}"


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    here = os.path.dirname(os.path.abspath(__file__))
    ap.add_argument("--rom", default=os.path.join(here, "..", "nes", "build", "neschess.nes"))
    ap.add_argument("--frames", type=int, default=600, help="thinking time per move in NES frames")
    ap.add_argument("--clock", default="", metavar="MOVES/MINUTES",
                    help="play on a clock instead, e.g. 60/10 (needs v11 or later); every frame from request to answer counts")
    ap.add_argument("--no-book", action="store_true", help="never play from the opening book (it only does from the "
                    "normal start position)")
    args = ap.parse_args()
    clock = [int(x) for x in args.clock.split("/")] if args.clock else None
    left = todo = 0
    syms = {}
    for line in open(args.rom.replace(".nes", ".syms")):
        addr, _, name = line.split()
        syms[name] = int(addr, 16)
    mb = syms["mailbox"]
    text_max = syms.get("mailbox_text", 1000)  # (cartridges before v12 have 1000)
    has_book = "mailbox_book" in syms and not args.no_book
    off_moves = OFF_TEXT + text_max
    nes = NES(args.rom)
    for _ in range(120):
        nes.step(1)
    if nes[mb + OFF_CMD] != 0x80:
        print("info string cartridge did not start", flush=True)
    position, fresh = "startpos", True
    for line in sys.stdin:
        t = line.split()
        if not t:
            continue
        if t[0] == "uci":
            print(f"id name NES chess cartridge ({args.frames / 60:.0f} s/move)\nid author mmxchess project\nuciok", flush=True)
        elif t[0] == "isready":
            print("readyok", flush=True)
        elif t[0] == "ucinewgame":
            fresh = True
            left = todo = 0
        elif t[0] == "position":
            position = line.strip()[len("position "):]
        elif t[0] == "go":
            text = position.encode()
            if len(text) >= text_max:
                text = shorten(position).encode()
            for i, b in enumerate(text + b"\0"):
                nes[mb + OFF_TEXT + i] = b
            budget = args.frames
            if clock:
                if not todo:
                    todo, left = clock[0], left + clock[1] * 3600
                budget = min(max(left, 1), 65535)
                nes[mb + off_moves] = todo
            # its opening book, in games from the normal start position: the value varies its choice
            normal = position.split(" moves")[0] == "startpos" or position.startswith(f"fen {START} ")
            if "mailbox_book" in syms:
                nes[mb + off_moves + 1] = random.randint(1, 255) if has_book and normal else 0
            nes[mb + OFF_TIME] = budget & 255
            nes[mb + OFF_TIME + 1] = budget >> 8
            nes[mb + OFF_CMD] = 3 if fresh else 1
            fresh = False
            waited = 0
            while nes[mb + OFF_CMD] != 2 and waited < budget * 4 + 600:
                nes.step(1)
                waited += 1
            if nes[mb + OFF_CMD] != 2:
                print("info string no answer from the cartridge", flush=True)
                print("bestmove resign", flush=True)
                continue
            if clock:
                left -= waited
                todo -= 1
                print(f"info string clock: {waited} frames, {left} left for {todo}", flush=True)
                if left < 0:
                    print("info string LOST ON TIME", flush=True)
                    print("bestmove resign", flush=True)
                    continue
            best = bytes(nes[mb + OFF_BEST + i] for i in range(6)).split(b"\0")[0].decode()
            used = nes[mb + OFF_USED] | nes[mb + OFF_USED + 1] << 8
            nodes = sum(nes[mb + OFF_NODES + i] << (8 * i) for i in range(4))
            score = nes[mb + OFF_SCORE] | nes[mb + OFF_SCORE + 1] << 8
            score -= 65536 if score > 32767 else 0
            print(f"info depth {nes[mb + OFF_DEPTH]} score cp {score} nodes {nodes} "
                  f"string {used} frames", flush=True)
            print(f"bestmove {best}", flush=True)
            nes[mb + OFF_CMD] = 0
        elif t[0] == "quit":
            break


if __name__ == "__main__":
    main()
