"""The piece-square tables by the kings' regions, from weights.h (the plain tables) and kings.txt (what
the region of a piece's own king and that of the enemy king add to them)."""
import os
import re


class Kings:
    def __init__(self, src, pst):
        t = open(os.path.join(os.path.dirname(src), "kings.txt")).read()
        ints = lambda name: list(map(int, re.search(name + r" = \{([^}]*)\}", t)[1].split(",")))
        self.pst = pst
        self.region = ints("king_region")  # of a king's square, a1 = 0 from its own side
        self.mirror, self.reflect = ints("king_mirror"), ints("king_reflect")
        self.n = len(self.mirror) // 2  # the second half: the same regions while there is a queen on the board
        self.part = {(n, int(r), int(p)): [tuple(map(int, m)) for m in re.findall(r"\{(-?\d+), (-?\d+)\}", v)]
                     for n, r, p, v in re.findall(r"(?m)^(own|enemy) (\d+) (\d+) = \{(.*)\}$", t)}

    def rows(self, a, b):
        """[piece][middlegame, endgame][square], White's view, for White's king in region a and Black's in b"""
        def value(t, q, own, enemy, k):
            v = self.pst[t * 64 + q][k]
            for name, r in (("own", own), ("enemy", enemy)):
                m = self.reflect[r]
                v += self.part[name, self.mirror[r] if m else r, t][q ^ 7 if m else q][k]
            return v
        return [[[value(t, s, a, b, k) if c == 0 else -value(t, s ^ 56, b, a, k) for s in range(64)] for k in range(2)]
                for c in range(2) for t in range(6)]

    def all(self):
        """by (queen on the board, region of White's king, region of Black's)"""
        return [self.rows(a + q, b + q) for q in (0, self.n) for a in range(self.n) for b in range(self.n)]


def interleave(planes):
    """One 256-byte page per piece, indexed by 0x88 square: a square leaves bits 3 and 7 clear,
    so four byte tables interleave, at +0, +8, +0x80 and +0x88."""
    out = [0] * 256
    for off, plane in zip((0, 8, 0x80, 0x88), planes):
        for s in range(64):
            out[(s >> 3) * 16 + (s & 7) + off] = plane[s] & 255
    return out


def pst_page(row):
    """low and high byte of the middlegame value, then of the endgame value"""
    return interleave([[v & 255 for v in row[0]], [v >> 8 for v in row[0]], [v & 255 for v in row[1]], [v >> 8 for v in row[1]]])
