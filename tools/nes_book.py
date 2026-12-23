#!/usr/bin/env python3
"""The opening book of the NES engine: grown with Stockfish, packed for the cartridge's ROM.

    tools/nes_book.py grow LOG [--sf build/sf16] [--jobs 3] [--hours 2] [--positions 80000]
    tools/nes_book.py pack LOG nes/book.bin --banks 31      (at any time, also while it grows)
    tools/nes_book.py show LOG [MOVES...]                   what the book knows after these moves

grow works best-first from the start position, for both colours: always at the position that is the
most likely to come up in a game. There our side gets the best move (or several, with weights, in
its first five moves), and every answer worth considering gets a probability: a softmax of
Stockfish's scores with a wide tail, since the opponents err. A move is judged half by its score and
half by what such an opponent does to it. LOG has one line for each finished position: run it again
to go on.

The first five moves are also judged by how the NES engine fares after them, which differs far
more than the scores (it plays 1...e5 much better than 1...c5): --results FILE has
{position: {move: [games, points]}} from its own games with the book (see tally).
    tools/nes_book.py tally LOG RESULTS GAMELOG...          adds games: book White, book Black, and so on

book.bin is what nes/book.c reads: 256-byte pages of 51 slots of five bytes: the low three of the
position's hash, then from + 64 * (weight & 3), to + 64 * (weight >> 2). The page follows from the
top 16 bits of the hash; a full page goes on in the next one; weight 0 is an empty slot, and the end.
"""
import argparse
import heapq
import json
import math
import os
import subprocess
import sys
import threading
import time

START = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq -"
CODE = {c: i + 1 for i, c in enumerate("PNBRQK")} | {c: i + 9 for i, c in enumerate("pnbrqk")}
LETTER = {v: k for k, v in CODE.items()}
CRC = []
for i in range(16):
    for _ in range(4):
        i = i >> 1 ^ (0xEDB88320 if i & 1 else 0)
    CRC.append(i)
SLOTS = 51
EARLY = 10  # plies from the start in which our side chooses between several moves


class Pos:
    """board: 64 piece codes as in engine.h, a1 = 0; castle: WK 1, WQ 2, BK 4, BQ 8; ep: a square, or None
    if no pawn can take there"""

    def __init__(self, fen):
        b, s, c, e = fen.split()[:4]
        self.board = [0] * 64
        for r, row in enumerate(b.split("/")):
            f = 0
            for ch in row:
                if ch.isdigit():
                    f += int(ch)
                else:
                    self.board[(7 - r) * 8 + f] = CODE[ch]
                    f += 1
        self.side = s == "b"
        self.castle = sum(1 << "KQkq".index(x) for x in c if x != "-")
        self.ep = None if e == "-" else ord(e[0]) - 97 + 8 * int(e[1]) - 8

    def fen(self):
        rows = []
        for r in range(7, -1, -1):
            s, n = "", 0
            for p in self.board[r * 8:r * 8 + 8]:
                if p:
                    s += (str(n) if n else "") + LETTER[p]
                    n = 0
                else:
                    n += 1
            rows.append(s + (str(n) if n else ""))
        c = "".join("KQkq"[i] for i in range(4) if self.castle >> i & 1) or "-"
        e = "-" if self.ep is None else "abcdefgh"[self.ep & 7] + str((self.ep >> 3) + 1)
        return f"{'/'.join(rows)} {'wb'[self.side]} {c} {e}"

    def play(self, mv):
        n = Pos.__new__(Pos)
        b = n.board = self.board[:]
        a, z = (ord(mv[i]) - 97 + 8 * int(mv[i + 1]) - 8 for i in (0, 2))
        p = b[a]
        t = p & 7
        if t == 1 and (a - z) % 8 and not b[z]:
            b[z + (8 if self.side else -8)] = 0
        if t == 6 and abs(a - z) == 2:
            r = z + 1 if z > a else z - 2
            b[(a + z) // 2], b[r] = b[r], 0
        b[z], b[a] = p, 0
        if len(mv) > 4:
            b[z] = "  nbrq".index(mv[4]) | p & 8
        n.castle = self.castle
        for s, bits in ((4, 3), (60, 12), (0, 2), (7, 1), (56, 8), (63, 4)):
            if s in (a, z):
                n.castle &= ~bits
        n.side = not self.side
        n.ep = None
        if t == 1 and abs(a - z) == 16:
            foe = 1 | (0 if self.side else 8)
            if ((z & 7) > 0 and b[z - 1] == foe) or ((z & 7) < 7 and b[z + 1] == foe):
                n.ep = (a + z) // 2
        return n

    def hash(self):
        h = 0xFFFFFFFF
        for p in self.board + [self.castle, 0 if self.ep is None else 8 + (self.ep & 7), int(self.side)]:
            h ^= p
            h = h >> 4 ^ CRC[h & 15]
        return h


class Stockfish:
    def __init__(self, cmd):
        self.p = subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, bufsize=1)
        self.pv = 0
        self.send("setoption name Hash value 64")

    def send(self, s):
        self.p.stdin.write(s + "\n")

    def search(self, fen, pv, nodes):
        """[(move, centipawns)], the best first"""
        if pv != self.pv:
            self.send(f"setoption name MultiPV value {pv}")
            self.pv = pv
        self.send(f"position fen {fen} 0 1\ngo nodes {nodes}")
        best, block, bad = [], [], False
        while True:
            t = self.p.stdout.readline().split()
            if not t:
                raise RuntimeError("Stockfish ended")
            if t[0] == "bestmove":
                return sorted(best, key=lambda x: -x[1])
            if "multipv" not in t or "score" not in t:
                continue
            if t[t.index("multipv") + 1] == "1":  # an iteration's lines, from the first move to the last
                block, bad = [], False
            i = t.index("score")
            v = int(t[i + 2])
            if t[i + 1] == "mate":
                v = 3000 - abs(v) if v > 0 else -3000 + abs(v)
            bad |= "upperbound" in t or "lowerbound" in t
            block.append((t[t.index("pv") + 1], v))
            if len(block) >= len(best) and not bad:
                best = block


def replies(r):
    """probabilities of the opponent's moves [move, score, ...]: mostly sensible ones, but with a tail"""
    r = [x[:2] for x in r if x[1] >= r[0][1] - 150]
    p = [0] * len(r)
    for share, t in ((0.65, 18), (0.35, 60)):
        q = [math.exp((v - r[0][1]) / t) for _, v in r]
        p = [a + share * b / sum(q) for a, b in zip(p, q)]
    return [(m, v, round(x, 4)) for (m, v), x in zip(r, p)]


class Book:
    """what is known, and the chance of each position to come up in a game (two games: one with each colour)"""

    def __init__(self, log, results=None, explore=-0.3):
        self.known, self.mass, self.ply, self.heap, self.explore = {}, {}, {}, [], explore
        self.results = json.load(open(results)) if results and os.path.exists(results) else {}
        self.add(START, 1.0, 0)
        try:
            for line in open(log):
                r = json.loads(line)
                if "m" in r:  # (probabilities anew: they may have been changed)
                    self.finish(r["f"], [x[:3] + [x[3] and replies(x[3])] for x in r["m"]])
                else:
                    self.white(replies(r["first"]))
        except FileNotFoundError:
            pass

    def white(self, first):
        """Black's book starts from White's first moves"""
        self.first = first
        for mv, _, p in first:
            self.add(Pos(START).play(mv).fen(), p, 1)

    def add(self, fen, m, ply):
        """more chance for a position: also for what follows it, if that is known"""
        self.mass[fen] = self.mass.get(fen, 0) + m
        self.ply[fen] = min(ply, self.ply.get(fen, ply))
        if self.known.get(fen):
            if m > 1e-8:
                self.spread(fen, m)
        elif fen not in self.known:
            heapq.heappush(self.heap, (-self.mass[fen], fen))

    def spread(self, fen, m):
        total = sum(x[2] for x in self.known[fen])
        for mv, _, w, answers in self.known[fen]:
            if answers:
                q = Pos(fen).play(mv)
                for a, _, p in answers:
                    self.add(q.play(a).fen(), m * w / total * p, self.ply.get(fen, 99) + 2)

    def finish(self, fen, moves):
        self.known[fen] = moves
        self.weigh(fen, moves)
        self.spread(fen, self.mass.get(fen, 0))

    def weigh(self, fen, moves):
        """how often to play each: only the best, but in the first moves the good ones by their results so
        far, a move's score counting as much as 40 games"""
        for x in moves:
            x[2] = 0
        if len(moves) < 2 or self.ply.get(fen, 99) >= EARLY:
            if moves:
                moves[0][2] = 1
            return
        got = self.results.get(fen, {})
        games = [(*got.get(x[0], (0, 0)), 0.0014 * (x[1] - moves[0][1])) for x in moves]
        n = sum(g[0] for g in games)
        level = (sum(g[1] - g[0] * g[2] for g in games) + 20) / (n + 40)
        value = [(40 * (level + d) + points) / (40 + k) + self.explore / math.sqrt(40 + k) for k, points, d in games]
        value = [v if i == 0 or x[3] else -1 for i, (x, v) in enumerate(zip(moves, value))]  # (not without answers)
        # variety while it is cheap: a move three points of a hundred worse comes up a third as often, later hardly ever
        soft = 0.025 if self.ply[fen] < 4 or self.explore > 0 else 0.008
        for x, v in zip(moves, value):
            x[2] = round(15 * math.exp((v - max(value)) / soft))

    def next(self):
        while self.heap:
            m, fen = heapq.heappop(self.heap)
            if fen not in self.known and -m == self.mass[fen]:
                self.known[fen] = []  # someone is at it
                return fen
        return None


def own_move(p, fen):
    """what the NES engine itself would play in its 10 seconds"""
    p.stdin.write(f"ucinewgame\nposition fen {fen} 0 1\ngo nodes 1800\n")
    p.stdin.flush()
    while True:
        t = p.stdout.readline().split()
        if t[0] == "bestmove":
            return t[1]


def study(sf, nes, fen, m, ply):
    """our moves in a position: [move, score, weight, answers], unplayed ones without answers"""
    effort = min(10.0, max(1.0, math.sqrt(m / 3e-4)))
    p = Pos(fen)
    r = sf.search(fen, 4, int(100000 * effort))
    if not r:
        return []
    if abs(r[0][1]) > 400 or sum(map(bool, p.board)) < 20:
        return [[r[0][0], r[0][1], 1, []]]  # the engine goes on alone
    r = [x for x in r if x[1] >= r[0][1] - (35 if ply < EARLY else 20)][:4 if ply < 6 else 3]
    mine = own_move(nes, fen) if nes else ""
    out = []
    for mv, v in r:
        a = sf.search(p.play(mv).fen(), 20 if ply < 4 else 8, int(40000 * effort))
        if a:
            a = replies(a)
            v = (v - a[0][1]) / 4 - sum(x[1] * x[2] for x in a) / 2
        else:
            v = 3000
        out.append([mv, round(v + 5 * (mv == mine)), 0, a])
    out.sort(key=lambda x: -x[1])
    if ply >= EARLY:
        for x in out[1:]:
            x[3] = []
    return out


def grow(a):
    book, lock, end = Book(a.log, a.results, a.explore), threading.Lock(), time.time() + 3600 * a.hours
    log = open(a.log, "a")
    if not hasattr(book, "first"):
        book.white(replies(Stockfish(a.sf).search(START, 20, 5000000)))
        log.write(json.dumps({"first": book.first}) + "\n")

    def work():
        sf = Stockfish(a.sf)
        nes = a.own and subprocess.Popen(a.own, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        while time.time() < end and len(book.known) < a.positions:
            with lock:
                fen = book.next()
            if not fen:
                time.sleep(0.2)
                continue
            moves = study(sf, nes, fen, book.mass[fen], book.ply[fen])
            with lock:
                book.finish(fen, moves)
                log.write(json.dumps({"f": fen, "m": moves}, separators=(",", ":")) + "\n")
                log.flush()
                if len(book.known) % 500 == 0:
                    print(time.strftime("%H:%M:%S"), summary(book), flush=True)
    t = [threading.Thread(target=work) for _ in range(a.jobs)]
    [x.start() for x in t]
    [x.join() for x in t]


def tally(a):
    book = Book(a.log)
    res = json.load(open(a.results)) if os.path.exists(a.results) else {}
    for name in a.gamelogs:
        for i, line in enumerate(open(name)):
            why, _, _, mv = line.rstrip("\n").split("\t")
            points = 0.5 if "mate by" not in why else int(why.endswith(("white", "black")[i % 2]))
            p = Pos(START)
            for k, m in enumerate(mv.split()[:EARLY]):
                f = p.fen()
                if k % 2 == i % 2 and any(x[0] == m for x in book.known.get(f, [])):
                    n = res.setdefault(f, {}).setdefault(m, [0, 0])
                    n[0] += 1
                    n[1] += points
                p = p.play(m)
    json.dump(res, open(a.results, "w"))


def summary(book):
    while book.heap and book.heap[0][1] in book.known:
        heapq.heappop(book.heap)
    c = [sum(book.mass.get(f, 0) for f, m in book.known.items() if m and (f.split()[1] == s)) for s in "wb"]
    return f"{len(book.known)} positions; moves from the book in a game: White {c[0]:.2f}, Black {c[1]:.2f}; least chance {-min(book.heap)[0]:.1e}"


def pages(entries, banks):
    """book.bin from [(position, [(move, weight)...])...], the most important first, as many as fit well"""
    n = banks * 32
    page, moves, fit, seen = [[] for _ in range(n)], 0, 0, {}
    for fen, mv in entries:
        if moves + len(mv) > 0.9 * n * SLOTS:
            break
        fit += 1
        h = Pos(fen).hash()
        if h in seen:
            print(f"the same hash: {fen} and {seen[h]}", file=sys.stderr)
            continue
        seen[h] = fen
        k = (h >> 16) * n >> 16
        for m, w in mv:
            while len(page[k]) == SLOTS:
                k = (k + 1) % n
            f, t = (ord(m[i]) - 97 + 8 * int(m[i + 1]) - 8 for i in (0, 2))
            if m[4:] in ("", "q"):
                page[k].append((h & 255, h >> 8 & 255, h >> 16 & 255, f | (w & 3) << 6, t | w >> 2 << 6))
                moves += 1
    print(f"{fit} of {len(entries)} positions, {moves} moves, {100 * moves / n / SLOTS:.0f}% of {banks} banks full")
    return b"".join(bytes(sum(p, ())).ljust(256, b"\0") for p in page)


def pack(a):
    book = Book(a.log, a.results, a.explore)
    known = sorted((f for f, m in book.known.items() if m), key=lambda f: -book.mass.get(f, 0))
    out = pages([(f, [(x[0], x[2]) for x in book.known[f] if x[2]]) for f in known], a.banks)
    open(a.out, "wb").write(out)
    print(summary(book))


def show(a):
    book = Book(a.log, a.results, a.explore)
    p = Pos(START)
    for m in a.moves:
        p = p.play(m)
    f = p.fen()
    print(f, f"{p.hash():08x}", "chance", book.mass.get(f))
    for mv, v, w, ans in book.known.get(f, []):
        print(f"{mv} {v:+d} weight {w}  answers:", " ".join(f"{m}({v:+d} {p:.2f})" for m, v, p in ans))


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = ap.add_subparsers(required=True)
    g = sub.add_parser("grow")
    g.add_argument("log")
    g.add_argument("--sf", default="build/sf16")
    g.add_argument("--own", help="the NES engine's modelled-time PC build: its own choice gets 5 centipawns more")
    g.add_argument("--jobs", type=int, default=3)
    g.add_argument("--hours", type=float, default=2)
    g.add_argument("--positions", type=int, default=100000)
    g.set_defaults(f=grow)
    g = sub.add_parser("pack")
    g.add_argument("log")
    g.add_argument("out")
    g.add_argument("--banks", type=int, required=True)
    g.set_defaults(f=pack)
    g = sub.add_parser("show")
    g.add_argument("log")
    g.add_argument("moves", nargs="*")
    g.set_defaults(f=show)
    g = sub.add_parser("tally")
    g.add_argument("log")
    g.add_argument("results")
    g.add_argument("gamelogs", nargs="+")
    g.set_defaults(f=tally)
    for g in sub.choices.values():
        if g is not sub.choices["tally"]:
            g.add_argument("--results")
            g.add_argument("--explore", type=float, default=-0.3,
                           help="above 0: more weight for the less tried moves, to gather results; below 0: less")
    a = ap.parse_args()
    a.f(a)
