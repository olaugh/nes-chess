#!/usr/bin/env python3
"""SPSA tuning of mmxchess's search constants (the UCI spin options it lists), in the style
of fishtest/OpenBench: each game pair plays theta + c*delta against theta - c*delta from
one opening with colours swapped, and theta moves by a_k * (wins - losses) * delta / c_k.

usage: spsa.py --engine build/mmxchess --pairs 10000 [--nodes 50000] [--concurrency 16]
               [--params A,B,...] [--out data/spsa.log]
Step sizes per parameter: c_end = max(1, (max - min) / 20); r_end = 0.002 (fishtest default),
a = r_end * c_end^2 * (A + N)^0.602 with A = N / 10.
"""
import argparse
import math
import random
import threading
from concurrent.futures import ThreadPoolExecutor

import match  # same directory: Engine, Referee, play_game


def read_options(path):
    e = match.Engine(path)
    e.send("isready")
    opts = {}
    e.p.stdin.write("uci\n")
    e.p.stdin.flush()
    while True:
        line = e.p.stdout.readline().split()
        if not line or line[0] == "uciok":
            break
        if line[:2] == ["option", "name"] and "spin" in line and line[2] != "Hash":
            d = dict(zip(line[3::2], line[4::2]))
            opts[line[2]] = (int(d["default"]), int(d["min"]), int(d["max"]))
    e.close()
    return opts


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--engine", required=True)
    ap.add_argument("--pairs", type=int, default=10000)
    ap.add_argument("--nodes", type=int, default=50000)
    ap.add_argument("--concurrency", type=int, default=16)
    ap.add_argument("--params", default="")
    ap.add_argument("--openings", default="build/openings_big.epd")
    ap.add_argument("--referee", default="build/mmxchess-v1")
    ap.add_argument("--out", default="data/spsa.log")
    ap.add_argument("--max-plies", type=int, default=600)
    ap.add_argument("--seed", type=int, default=1)
    args = ap.parse_args()
    args.base = args.inc = 0

    opts = read_options(args.engine)
    if args.params:
        opts = {k: v for k, v in opts.items() if k in args.params.split(",")}
    names = sorted(opts)
    theta = {k: float(opts[k][0]) for k in names}
    N = args.pairs
    A = N / 10
    c_end = {k: max(1.0, (opts[k][2] - opts[k][1]) / 20) for k in names}
    r_end = 0.002
    a_end = {k: r_end * c_end[k] ** 2 for k in names}
    a0 = {k: a_end[k] * (A + N) ** 0.602 for k in names}
    c0 = {k: c_end[k] * N ** 0.101 for k in names}

    openings = [l.strip() for l in open(args.openings) if l.strip()]
    rng = random.Random(args.seed)
    lock = threading.Lock()
    state = {"k": 0, "w": 0, "d": 0, "l": 0}
    local = threading.local()
    log = open(args.out, "a")
    log.write(f"# SPSA {N} pairs, {args.nodes} nodes/move, params {names}\n")

    def clamp(k, v):
        return min(max(v, opts[k][1]), opts[k][2])

    def worker(i):
        if not hasattr(local, "e1"):
            local.e1, local.e2 = match.Engine(args.engine), match.Engine(args.engine)
            local.e1.nodes = local.e2.nodes = args.nodes
            local.ref = match.Referee(args.referee)
        with lock:
            k = state["k"]
            state["k"] += 1
            ck = {n: c0[n] / (k + 1) ** 0.101 for n in names}
            ak = {n: a0[n] / (A + k + 1) ** 0.602 for n in names}
            delta = {n: rng.choice((-1, 1)) for n in names}
            plus = {n: round(clamp(n, theta[n] + ck[n] * delta[n])) for n in names}
            minus = {n: round(clamp(n, theta[n] - ck[n] * delta[n])) for n in names}
            fen = openings[rng.randrange(len(openings))]
        for e, vals in ((local.e1, plus), (local.e2, minus)):
            for n, v in vals.items():
                e.send(f"setoption name {n} value {v}")
        r1 = match.play_game(local.e1, local.e2, local.ref, fen, args)        # plus as white
        r2 = 1.0 - match.play_game(local.e2, local.e1, local.ref, fen, args)  # plus as black
        result = (r1 + r2) - 1.0  # plus's (wins - losses) / 2 over the pair, in [-1, 1]
        with lock:
            for n in names:
                theta[n] = clamp(n, theta[n] + ak[n] * 2 * result * delta[n] / ck[n])
            for r in (r1, r2):
                state["w" if r == 1 else "d" if r == 0.5 else "l"] += 1
            done = state["w"] + state["d"] + state["l"]
            if done % 200 == 0:
                log.write(f"games {done}: " + " ".join(f"{n}={theta[n]:.1f}" for n in names) + "\n")
                log.flush()

    with ThreadPoolExecutor(max_workers=args.concurrency) as ex:
        list(ex.map(worker, range(N)))
    log.write("final: " + " ".join(f"{n}={round(theta[n])}" for n in names) + "\n")
    log.close()


if __name__ == "__main__":
    main()
