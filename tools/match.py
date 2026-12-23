#!/usr/bin/env python3
"""Minimal UCI match runner (stand-in for fastchess).

Plays each opening twice with colors swapped, runs game pairs in parallel, referees with
an mmxchess process (legality, mate, stalemate, 50 moves, threefold, bare material), and
reports W/D/L plus an Elo estimate from pentanomial pair statistics.

usage: match.py --e1 CMD --e2 CMD --openings FILE [--pairs N] [--tc 4+0.04 | --nodes N]
                [--concurrency 12] [--referee build/mmxchess]
"""
import argparse
import math
import os
import shlex
import tempfile
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor


class Engine:
    def __init__(self, cmd, options=()):
        self.p = subprocess.Popen(shlex.split(cmd), stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL, text=True, bufsize=1)
        self.send("uci")
        self.wait_for("uciok")
        for opt in options:
            name, value = opt.split("=", 1)
            self.send(f"setoption name {name} value {value}")

    def send(self, s):
        self.p.stdin.write(s + "\n")
        self.p.stdin.flush()

    def wait_for(self, prefix):
        while True:
            line = self.p.stdout.readline()
            if not line:
                raise RuntimeError("engine died")
            if line.startswith(prefix):
                return line.strip()

    def ready(self):
        self.send("isready")
        self.wait_for("readyok")

    def new_game(self, fen):
        self.send("ucinewgame")
        self.ready()

    def think(self, fen, moves, clock, inc):
        self.send(f"position fen {fen}" + (" moves " + " ".join(moves) if moves else ""))
        nodes = getattr(self, "nodes", 0)
        if getattr(self, "movetime", 0):
            self.send(f"go movetime {self.movetime}")
        elif nodes:
            self.send(f"go nodes {nodes}")
        else:
            self.send(f"go wtime {int(clock[0] * 1000)} btime {int(clock[1] * 1000)} "
                      f"winc {int(inc * 1000)} binc {int(inc * 1000)}")
        return self.wait_for("bestmove").split()[1]

    def close(self):
        try:
            self.send("quit")
            self.p.wait(timeout=2)
        except Exception:
            self.p.kill()


class XBEngine:
    """An xboard (CECP v1) engine at a fixed time per move ("st"), as Crafty 16.3 expects:
    no force mode; the engine answers the opponent's move by itself, and "go" makes it
    move when it is to play at the start."""

    def __init__(self, cmd, st, init=()):
        self.dir = tempfile.mkdtemp(prefix="xb-")  # Crafty writes logs and learning files
        argv = shlex.split(cmd)
        argv[0] = os.path.abspath(argv[0])  # it runs in its own directory
        self.p = subprocess.Popen(argv, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                  stderr=subprocess.DEVNULL, text=True, bufsize=1, cwd=self.dir)
        self.st, self.init = st, list(init)
        self.send("xboard")
        self.nodes = 0

    def send(self, s):
        self.p.stdin.write(s + "\n")
        self.p.stdin.flush()

    def new_game(self, fen):
        self.send("new")
        for c in ["easy", f"st {self.st}"] + self.init:
            self.send(c)
        self.send(f"setboard {fen}")
        self.synced = 0

    def think(self, fen, moves, clock, inc):
        pending = moves[self.synced:]
        if pending:
            for m in pending:
                self.send(m)
        else:
            self.send("go")
        while True:
            line = self.p.stdout.readline()
            if not line:
                raise RuntimeError("xboard engine died")
            t = line.split()
            if line.lower().startswith("illegal move"):
                ANOMALIES["xb_illegal"] += 1
                print(f"xboard engine rejected a move: {line.strip()} (fen {fen} moves {' '.join(moves)})",
                      file=sys.stderr)
            if len(t) >= 2 and t[0] == "move":
                self.synced = len(moves) + 1
                return t[1].lower()
            if t and t[0] == "resign":
                return "resign"

    def close(self):
        try:
            self.send("quit")
            self.p.wait(timeout=2)
        except Exception:
            self.p.kill()


class Referee(Engine):
    def state(self, fen, moves):
        self.send(f"position fen {fen}" + (" moves " + " ".join(moves) if moves else ""))
        self.send("gamestate")
        return self.wait_for("gamestate").split()[1]

    def legal(self, fen, moves, mv):
        self.send(f"position fen {fen}" + (" moves " + " ".join(moves) if moves else ""))
        self.send(f"islegal {mv}")
        return self.wait_for("islegal").split()[1] == "1"


ANOMALIES = {"illegal": 0, "time": 0, "maxply": 0, "xb_illegal": 0, "resign": 0}
GAMELOG = None


def log_game(fen, moves, reason):
    if GAMELOG:
        with open(GAMELOG, "a") as f:
            f.write(f"{reason}\t{len(moves)}\t{fen}\t{' '.join(moves)}\n")


def play_game(white, black, ref, fen, args):
    """Returns 1, 0.5 or 0 from White's point of view."""
    engines = [white, black]
    side = 0 if fen.split()[1] == "w" else 1
    clock = [args.base, args.base]
    moves = []
    for e in engines:
        e.new_game(fen)
    for _ in range(args.max_plies):
        e = engines[side]
        nodes = getattr(e, "nodes", 0)
        t0 = time.monotonic()
        mv = e.think(fen, moves, clock, args.inc)  # clocks are indexed by color
        used = time.monotonic() - t0
        if mv == "resign":
            ANOMALIES["resign"] += 1
            log_game(fen, moves, "resign by " + ("white" if side == 0 else "black"))
            return 0.0 if side == 0 else 1.0
        if mv == "draw":  # an engine that ends drawn games by its own rules (tools/cm_uci.py)
            log_game(fen, moves, "draw claimed by " + ("white" if side == 0 else "black"))
            return 0.5
        if isinstance(e, XBEngine):
            pass  # fixed time per move: the engine manages it
        elif getattr(e, "untimed", False):
            pass  # keeps its own (emulated) time
        elif not nodes:
            clock[side] -= used
            if clock[side] < 0:
                ANOMALIES["time"] += 1
                return 0.0 if side == 0 else 1.0
            clock[side] += args.inc
        if not ref.legal(fen, moves, mv):
            print(f"illegal move {mv} from {'white' if side == 0 else 'black'} in {fen} moves {' '.join(moves)}",
                  file=sys.stderr)
            ANOMALIES["illegal"] += 1
            return 0.0 if side == 0 else 1.0
        moves.append(mv)
        st = ref.state(fen, moves)
        if st == "checkmate":
            log_game(fen, moves, "checkmate by " + ("white" if side == 0 else "black"))
            return 1.0 if side == 0 else 0.0
        if st != "ongoing":
            log_game(fen, moves, st)
            return 0.5
        side ^= 1
    ANOMALIES["maxply"] += 1
    return 0.5


def sprt_llr(penta, elo0, elo1):
    """GSPRT log-likelihood ratio from pentanomial pair counts (as fishtest/fastchess):
    LLR ~= N (s1 - s0)(2 mu - s0 - s1) / (2 var), per-pair score mu and variance var."""
    n = sum(penta)
    if n < 2:
        return 0.0
    xs = [0, 0.25, 0.5, 0.75, 1.0]
    probs = [(c + 0.001) / (n + 0.005) for c in penta]  # avoid a zero variance early on
    mu = sum(p * x for p, x in zip(probs, xs))
    var = sum(p * (x - mu) ** 2 for p, x in zip(probs, xs))
    s0 = 1 / (1 + 10 ** (-elo0 / 400))
    s1 = 1 / (1 + 10 ** (-elo1 / 400))
    return n * (s1 - s0) * (2 * mu - s0 - s1) / (2 * var)


def elo(score):
    score = min(max(score, 1e-6), 1 - 1e-6)
    return -400 * math.log10(1 / score - 1)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--e1", required=True)
    ap.add_argument("--e2", required=True)
    ap.add_argument("--openings", required=True)
    ap.add_argument("--pairs", type=int, default=100)
    ap.add_argument("--tc", default="4+0.04")
    ap.add_argument("--nodes", type=int, default=0, help="fixed nodes per move for both engines")
    ap.add_argument("--nodes1", type=int, default=0, help="fixed nodes per move for e1 (overrides --nodes)")
    ap.add_argument("--nodes2", type=int, default=0, help="fixed nodes per move for e2 (overrides --nodes)")
    ap.add_argument("--movetime2", type=int, default=0, help="milliseconds per move for e2 (use with --untimed2)")
    ap.add_argument("--untimed2", action="store_true",
                    help="never charge e2's clock: for an engine that keeps its own time, such as an "
                         "emulated one (tools/cm_uci.py) whose wall-clock time is meaningless")
    ap.add_argument("--concurrency", type=int, default=12)
    ap.add_argument("--referee", default="build/mmxchess")
    ap.add_argument("--max-plies", type=int, default=600)
    ap.add_argument("--e2xboard-st", type=float, default=0,
                    help="e2 is an xboard engine searching this many seconds per move")
    ap.add_argument("--e2xboard-init", action="append", default=[], help="extra xboard commands for e2")
    ap.add_argument("--sprt", nargs=2, type=float, metavar=("ELO0", "ELO1"),
                    help="stop early when the SPRT (alpha = beta = 0.05) accepts H0 or H1; --pairs is the cap")
    ap.add_argument("--gamelog", default=None, help="append one line per game: ending, plies, fen, moves")
    ap.add_argument("--e1opt", action="append", default=[], help="UCI option name=value for e1 (repeatable)")
    ap.add_argument("--e2opt", action="append", default=[], help="UCI option name=value for e2 (repeatable)")
    args = ap.parse_args()
    global GAMELOG
    GAMELOG = args.gamelog
    base, inc = args.tc.split("+")
    args.base, args.inc = float(base), float(inc)

    openings = [l.strip() for l in open(args.openings) if l.strip()]
    lock = threading.Lock()
    penta = [0] * 5  # pair results for e1: 0, 0.5, 1, 1.5, 2 points
    wdl = [0, 0, 0]  # e1 wins, draws, losses
    local = threading.local()

    stop = threading.Event()
    bounds = (math.log(0.05 / 0.95), math.log(0.95 / 0.05))

    def worker(i):
        if stop.is_set():
            return
        if not hasattr(local, "e1"):
            local.e1 = Engine(args.e1, args.e1opt)
            local.e2 = (XBEngine(args.e2, args.e2xboard_st, args.e2xboard_init) if args.e2xboard_st
                        else Engine(args.e2, args.e2opt))
            local.ref = Referee(args.referee)
            local.e1.nodes = args.nodes1 or args.nodes
            local.e2.nodes = args.nodes2 or args.nodes
            local.e2.untimed = args.untimed2
            local.e2.movetime = args.movetime2
        fen = openings[i % len(openings)]
        a = play_game(local.e1, local.e2, local.ref, fen, args)          # e1 white
        b = 1.0 - play_game(local.e2, local.e1, local.ref, fen, args)    # e1 black
        with lock:
            penta[int((a + b) * 2)] += 1
            for r in (a, b):
                wdl[0 if r == 1 else 1 if r == 0.5 else 2] += 1
            n = sum(penta)
            if args.sprt and not stop.is_set() and n >= 100:  # no early stop on a handful of pairs
                llr = sprt_llr(penta, *args.sprt)
                if llr <= bounds[0] or llr >= bounds[1]:
                    stop.set()
                    report(penta, wdl)
                    print(f"SPRT [{args.sprt[0]:g}, {args.sprt[1]:g}]: LLR {llr:.2f} -> "
                          f"{'H1 accepted (better)' if llr > 0 else 'H0 accepted (not better)'}", flush=True)
                    return
            if n % 10 == 0 or n == args.pairs:
                report(penta, wdl)

    def report(penta, wdl):
        n = sum(penta)
        xs = [0, 0.25, 0.5, 0.75, 1.0]
        mu = sum(p * x for p, x in zip(penta, xs)) / n
        var = sum(p * (x - mu) ** 2 for p, x in zip(penta, xs)) / n
        se = math.sqrt(var / n) if n > 1 else 0
        lo, hi = elo(mu - 1.96 * se), elo(mu + 1.96 * se)
        llr = f"  LLR {sprt_llr(penta, *args.sprt):.2f}" if args.sprt else ""
        print(f"pairs {n}: W {wdl[0]} D {wdl[1]} L {wdl[2]}  score {mu:.3f}  "
              f"Elo {elo(mu):+.1f} [{lo:+.1f}, {hi:+.1f}]  penta {penta}{llr}  {ANOMALIES}", flush=True)

    with ThreadPoolExecutor(max_workers=args.concurrency) as ex:
        list(ex.map(worker, range(args.pairs)))


if __name__ == "__main__":
    main()
