/* NES chess engine core: board, moves, evaluation and search. Portable C written for the
 * 6502 (8-bit squares and counters, globals instead of pointers, table lookups instead of
 * shifts and multiplies); see engine.h. */
#include <stddef.h>
#include <string.h>
#include "engine.h"
#ifdef ENGINE_NES
#define ROMTAB __attribute__((section(".prg_rom_0.tables")))
#define EVALBANK(n) __attribute__((section(".prg_rom_" #n ".tables")))
/* Bank king_bank (the piece-square tables for where the kings are, and with a copy of the rest of
 * bank 0 in each: tables, gen_captures) is at $8000 except while gen_quiets runs from bank 1 and the
 * evaluation from banks 2 (eval_window), 3 (its pieces), 4 (its pawns) and 5 (material). The NMI handler touches
 * neither the banks nor the select register. */
#define EVAL_BANK(n) (*(volatile u8 *)0x8000 = 6, *(volatile u8 *)0x8001 = (n))
#else
#define EVAL_BANK(n) ((void)0)
#endif
#include "tables.h"

/* the zero page: what the assembly uses most (it takes the addresses for one byte) */
#ifdef __mos__
#define ZP __attribute__((section(".zp.bss")))
#else
#define ZP
#endif

/* 256 entries: every 0x88 index, with OFFBOARD in the ones off the board, so a ray scan in
 * gen6502.s stops at the first nonzero byte with no separate edge test */
#ifdef __mos__
extern u8 board_guard[33]; /* right before board (eval6502.s) */
#else
u8 board[256];
#endif
u8 side ZP, castle ZP, ep ZP, halfmove ZP;
u8 plist[2][16], pcount[2] ZP;
u8 pindex[128];
u32 key ZP;
s16 mg ZP, eg ZP; /* piece-square totals (material included), White's view */
u8 phase ZP;
u32 nodes ZP;
s16 search_score;
u8 search_depth, search_stop ZP;
#ifdef EVAL_STATS
u32 n_eval, n_full, n_pk, n_noisy, n_quiet, n_make, n_main, n_added; /* search events, for the cost model */
#endif

static const u8 phase_inc[7] = {0, 0, 1, 1, 2, 4, 0};
static const u8 type_bit[7] = {0, 2, 4, 8, 16, 32, 64};
/* Offsets as unsigned bytes: adding them to a u8 square wraps mod 256, which is all the 0x88
 * board needs, and the 6502 code then has no sign extension or 16-bit carries. */
static const u8 kn_off[8] = {33, 31, 18, 14, (u8)-33, (u8)-31, (u8)-18, (u8)-14};
static const u8 kg_off[8] = {17, 15, (u8)-17, (u8)-15, 16, (u8)-16, 1, (u8)-1}; /* diagonals, lines */

/* ---- undo records (search plies) and position keys for repetitions (game + search) ---- */
/* Undo records as parallel arrays indexed by ply: an 8-bit index on the 6502 instead of a
 * multiply by the record size. */
#define MAX_UNDO (MAX_PLY + 2)
/* (not static: make6502.s uses them) */
u8 u_from[MAX_UNDO] BIGRAM, u_to[MAX_UNDO] BIGRAM, u_flag[MAX_UNDO] BIGRAM;
u8 u_cap[MAX_UNDO] BIGRAM, u_castle[MAX_UNDO] BIGRAM, u_ep[MAX_UNDO] BIGRAM;
u8 u_half[MAX_UNDO] BIGRAM, u_phase[MAX_UNDO] BIGRAM;
#ifdef __mos__ /* by bytes, for the same reason */
u8 u_key0[MAX_UNDO] BIGRAM, u_key1[MAX_UNDO] BIGRAM, u_key2[MAX_UNDO] BIGRAM;
u8 u_mg0[MAX_UNDO] BIGRAM, u_mg1[MAX_UNDO] BIGRAM, u_eg0[MAX_UNDO] BIGRAM, u_eg1[MAX_UNDO] BIGRAM;
#define SAVE_KEY(k) (u_key0[k] = (u8)key, u_key1[k] = (u8)(key >> 8), u_key2[k] = (u8)(key >> 16))
#define KEY_BACK(k) (key = u_key0[k] | (u16)u_key1[k] << 8 | (u32)u_key2[k] << 16)
#else
u32 u_key[MAX_UNDO];
s16 u_mg[MAX_UNDO], u_eg[MAX_UNDO];
#define SAVE_KEY(k) (u_key[k] = key)
#define KEY_BACK(k) (key = u_key[k])
#endif
#define MAX_REP 144 /* the last 100 of the game, and the search's */
u8 rep_lo[MAX_REP] BIGRAM, rep_hi[MAX_REP] BIGRAM; /* the key's low 16 bits */
#define NOTE_REP() (rep_lo[hply] = (u8)key, rep_hi[hply] = (u8)(key >> 8))
u8 usp ZP; /* undo records in use */
u16 hply ZP; /* rep_lo and rep_hi[hply] are the current position's; under MAX_REP */

/* ---- move stack ---- */
#ifndef MAX_MOVES
#define MAX_MOVES 416
#endif
#ifdef __mos__
extern Move mv[MAX_MOVES]; /* gen6502.s */
#else
Move mv[MAX_MOVES];
#endif
#define GEN_ROOM 224 /* entries that hold any position's moves */
#ifdef __mos__
/* Never entered twice at once (no recursion, nor use in the NMI handler): locals at fixed
 * addresses. The compiler can't see that itself, as the assembly might call back. */
#define USED __attribute__((used)) /* by the assembly */
#define NOREC __attribute__((nonreentrant))
void gen_quiets(void); /* gen6502.s, bank 1: also scores them */
#else
#define USED
#define NOREC
#endif
Move *mtop ZP; /* next free entry (zero page: the assembly writes moves through it) */

u8 play_move(Move m);
static u8 same(Move a, Move b);

/* ---- piece placement: scored versions (key, tables, phase) for make, raw for unmake ---- */
#define KING_BANK 8 /* the first of the KING_SETS (* 2) banks; nes_banks.py makes them */
#ifdef __mos__
void put_piece(u8 sq, u8 p); /* make6502.s */
void keep_totals(void);      /* mg and eg into the record of the current position */
u8 page0[2] ZP, page8[2] ZP; /* its pointers: low bytes 0 and 8 */
void king_setup(void);
_Static_assert(KING_SETS == 25 && KING_BANK == 8, "see make6502.s");
u8 king_bank ZP;     /* king_region[] of both kings + any_queen + KING_BANK */
u8 any_queen BIGRAM; /* KING_SETS if there is one */
#else
/* Rows by piece code (colour bit 3, type 1..6), indexed by square 0..63: one pointer, then an
 * 8-bit offset, which the 6502 does as (row),y. */
#define ROWS(t) {0, t[0], t[1], t[2], t[3], t[4], t[5], 0, 0, t[6], t[7], t[8], t[9], t[10], t[11], 0}
const u32 *const zob_row[16] = ROWS(zob_piece);
static u8 nqueen[2];
static u8 king_set; /* which of the piece-square tables: king_region[] of both kings + KING_SETS if there is a queen */
#define PST(p, k, sq) pst_pc[king_set][TYPE(p) - 1 + 6 * COLOR(p)][k][SQ64(sq)]
static void pst_in(u8 p, u8 sq) {
    mg += PST(p, 0, sq);
    eg += PST(p, 1, sq);
}
static void pst_out(u8 p, u8 sq) {
    mg -= PST(p, 0, sq);
    eg -= PST(p, 1, sq);
}
static u8 which_set(void) {
    return king_region[plist[0][0]] + king_region[plist[1][0] + 8] + (nqueen[0] || nqueen[1] ? KING_SETS : 0);
}
/* The totals afresh, from the tables for the position. */
static void king_setup(void) {
    king_set = which_set();
    mg = eg = 0;
    for (u8 c = 0; c < 2; c++)
        for (u8 i = 0; i < pcount[c]; i++) pst_in(board[plist[c][i]], plist[c][i]);
}
static void raw_put(u8 sq, u8 p) {
    u8 c = COLOR(p), i = pcount[c]++;
    if (TYPE(p) == QUEEN) nqueen[c]++;
    board[sq] = p;
    plist[c][i] = sq;
    pindex[sq] = i;
}
static void raw_del(u8 sq) {
    u8 c = COLOR(board[sq]), i = pindex[sq], last = --pcount[c], ls = plist[c][last];
    if (TYPE(board[sq]) == QUEEN) nqueen[c]--;
    plist[c][i] = ls;
    pindex[ls] = i;
    board[sq] = EMPTY;
}
static void raw_move(u8 from, u8 to) {
    u8 p = board[from], i = pindex[from];
    board[to] = p;
    board[from] = EMPTY;
    plist[COLOR(p)][i] = to;
    pindex[to] = i;
}
static void put_piece(u8 sq, u8 p) {
    raw_put(sq, p);
    key ^= zob_row[p][SQ64(sq)];
    pst_in(p, sq);
    phase += phase_inc[TYPE(p)];
}
static void del_piece(u8 sq) {
    u8 p = board[sq];
    key ^= zob_row[p][SQ64(sq)];
    pst_out(p, sq);
    phase -= phase_inc[TYPE(p)];
    raw_del(sq);
}
static void move_piece(u8 from, u8 to) {
    u8 p = board[from];
    const u32 *z = zob_row[p];
    key ^= z[SQ64(from)] ^ z[SQ64(to)];
    pst_out(p, from);
    pst_in(p, to);
    raw_move(from, to);
}
#endif

/* ---- attacks ---- */
/* (An assembly version was no faster: a call out of the C code costs make_move more in saved
 * registers than the routine gains, since LTO inlines and specializes this one.) */
#ifdef __mos__
u8 attacked(u8 sq, u8 by); /* qs6502.s */
#else
u8 attacked(u8 sq, u8 by) {
    u8 x;
    if (by == 0) {
        x = sq - 15;
        if (!(x & 0x88) && board[x] == PAWN) return 1;
        x = sq - 17;
        if (!(x & 0x88) && board[x] == PAWN) return 1;
    } else {
        x = sq + 15;
        if (!(x & 0x88) && board[x] == (PAWN | BLACK_BIT)) return 1;
        x = sq + 17;
        if (!(x & 0x88) && board[x] == (PAWN | BLACK_BIT)) return 1;
    }
    u8 n = pcount[by];
    for (u8 i = 0; i < n; i++) {
        u8 s = plist[by][i], t = TYPE(board[s]);
        if (t == PAWN) continue;
        u8 d = (u8)(sq + 119 - s);
        if (!(atk_mask[d] & type_bit[t])) continue;
        if (t == KNIGHT || t == KING) return 1;
        u8 st = (u8)atk_step[d];
        x = s + st;
        while (x != sq && !board[x]) x += st;
        if (x == sq) return 1;
    }
    return 0;
}
#endif

/* Check status of the position after each search move, computed in make_move (cheaply, from
 * the move itself) instead of by a full attack test at every node. (On the 6502 it also tells
 * which piece gives the check: make6502.s.) */
u8 u_check[MAX_UNDO] BIGRAM;
static u8 usp_m(void);
u8 in_check(void) {
    u8 k = usp_m();
    return k ? u_check[k - 1] : attacked(plist[side][0], side ^ 1);
}

#ifndef __mos__ /* make6502.s has these two */
/* After a piece left `from`: does a slider of colour `by` now hit the king on ks along the line
 * through `from`? Only that line can have opened. */
static u8 opened(u8 ks, u8 from, u8 by) {
    u8 d = (u8)(ks + 119 - from), m = atk_mask[d] & (type_bit[BISHOP] | type_bit[ROOK]), x = ks, st, p;
    if (!m) return 0;
    st = (u8)atk_step[d]; /* towards the king */
    do x -= st; while (!board[x]);
    p = board[x];
    return p != OFFBOARD && COLOR(p) == by && (type_bit[TYPE(p)] & (m | type_bit[QUEEN]));
}

/* After a normal move (from, to) by the side that just moved, is the side to move in check?
 * Directly by the moved piece, or by a line it uncovered. Special moves use the full test. */
static u8 gives_check(u8 from, u8 to, u8 fl) {
    u8 ks = plist[side][0], mover = side ^ 1;
    if (fl & (F_EP | F_CASTLE | 7)) return attacked(ks, mover);
    u8 p = board[to], t = TYPE(p), d, x, st;
    if (t == PAWN) {
        if (mover == 0 ? (ks == (u8)(to + 15) || ks == (u8)(to + 17)) : (ks == (u8)(to - 15) || ks == (u8)(to - 17)))
            return 1;
    } else {
        d = (u8)(ks + 119 - to);
        if (atk_mask[d] & type_bit[t]) {
            if (t == KNIGHT || t == KING) return 1;
            st = (u8)atk_step[d];
            x = to + st;
            while (x != ks && !board[x]) x += st;
            if (x == ks) return 1;
        }
    }
    return opened(ks, from, mover);
}

#endif

/* ---- move generation (pseudo-legal) ---- */
/* Captures, en passant and queen promotions get their ordering score as they are generated;
 * captures of victim types below gen_minv (the capture search's delta pruning) are skipped. */
u8 gen_minv ZP;
static u8 add_sc;
static void add(u8 f, u8 t, u8 fl) {
    if (mtop != mv + MAX_MOVES) {
        mtop->from = f;
        mtop->to = t;
        mtop->flag = fl;
        mtop->sc = add_sc;
        mtop++;
    }
}

#define GEN_NOISY 1
#define GEN_QUIET 2
#define GEN_ALL 3
#ifndef __mos__
/* Everything but captures and queen promotions, except castling. */
static void gen_quiets(void) {
    u8 us = side, n = pcount[us], them8 = (us ^ 1) << 3; /* colour bit of enemy pieces */
    for (u8 i = 0; i < n; i++) {
        u8 from = plist[us][i], t = TYPE(board[from]), to;
        if (t == PAWN) {
            u8 rank = from >> 4, promo = rank == (us ? 1 : 6);
            to = us ? from - 16 : from + 16;
            if (promo) {
                for (u8 k = 0; k < 3; k++) {
                    u8 c = k == 0 ? to - 1 : k == 1 ? to + 1 : to, q = board[c];
                    if (k == 2 ? q : !q || q == OFFBOARD || (q & BLACK_BIT) != them8) continue;
                    add(from, c, KNIGHT);
                    add(from, c, ROOK);
                    add(from, c, BISHOP);
                }
            } else if (!board[to]) {
                add(from, to, 0);
                if (rank == (us ? 6 : 1)) {
                    u8 t2 = us ? to - 16 : to + 16;
                    if (!board[t2]) add(from, t2, F_DOUBLE);
                }
            }
        } else if (t == KNIGHT || t == KING) {
            const u8 *o = t == KNIGHT ? kn_off : kg_off;
            for (u8 k = 0; k < 8; k++) {
                to = from + o[k];
                if (!board[to]) add(from, to, 0);
            }
        } else {
            u8 k0 = t == ROOK ? 4 : 0, k1 = t == BISHOP ? 4 : 8;
            for (u8 k = k0; k < k1; k++)
                for (to = from + kg_off[k]; !board[to]; to += kg_off[k]) add(from, to, 0);
        }
    }
}
#endif

/* ---- quiet move ordering ---- */
/* History by piece type (both colours share it) and to-square: two types share 128 bytes, one in
 * the on-board half of each 0x88 row and one in the off-board half. */
u8 hist[384] BIGRAM;
#define HIST(t, to) hist[((((t) - 1) & 6) << 6) + ((((t) - 1) & 1) << 3) + (to)]
/* What scores more than its history: the older killer, the newer one, the hash move. */
#define KILLER 189
u8 spec_from[3] BIGRAM, spec_to[3] BIGRAM, spec_flag[3] BIGRAM;

static u8 quiet_score(u8 from, u8 to, u8 fl) {
    static const u8 spec_sc[3] = {KILLER, KILLER + 1, 255};
    for (u8 k = 3; k--;)
        if (from == spec_from[k] && to == spec_to[k] && fl == spec_flag[k]) return spec_sc[k];
    return fl & 7 ? 0 : HIST(TYPE(board[from]), to);
}

static void add_castle(u8 from, u8 to) {
    add_sc = quiet_score(from, to, F_CASTLE);
    add(from, to, F_CASTLE);
}

static u8 gen_overflow; /* a list was not generated: the move stack was nearly full */
/* Captures by victim, for the capture stages: for each enemy piece worth at least gen_minv, the
 * pawns that hit it, then the pieces whose geometry fits (a table by square difference) and
 * whose ray is clear. A piece that takes a lesser one defended by a pawn loses material: left
 * out with gen_safe (the capture search), else scored below LOSING, which the search tries among
 * the quiet moves. Then en passant and queen promotions. */
#define LOSING 100
u8 gen_safe ZP;
#ifdef __mos__
void gen_captures(void); /* gen6502.s: the same as below */
#else
static void gen_captures(void) {
    static const u8 lesser[7] = {0, KNIGHT, ROOK, ROOK, QUEEN, KING, 7}; /* attackers from here up lose */
    u8 us = side, them = us ^ 1, own = PAWN | (us << 3), foe = own ^ BLACK_BIT;
    u8 p1 = us ? 15 : (u8)-15, p2 = us ? 17 : (u8)-17, last = us ? 0 : 0x70;
    for (u8 i = pcount[them]; --i;) {
        u8 v = plist[them][i], t = TYPE(board[v]);
        if (t < gen_minv) continue;
        if ((v & 0x70) != last) { /* promotions come later */
            add_sc = 200 + 8 * t - PAWN;
            if (board[(u8)(v + p1)] == own) add(v + p1, v, 0);
            if (board[(u8)(v + p2)] == own) add(v + p2, v, 0);
        }
        u8 held = board[(u8)(v - p1)] == foe || board[(u8)(v - p2)] == foe;
        for (u8 j = pcount[us]; j--;) {
            u8 a = plist[us][j], at = TYPE(board[a]);
            if (at == PAWN || !(atk_mask[(u8)(a - v + 119)] & type_bit[at])) continue;
            if (at >= BISHOP && at != KING) {
                u8 x = v, d = ray_step[(u8)(a - v + 119)];
                do x += d; while (!board[x]);
                if (x != a) continue;
            }
            add_sc = 200 + 8 * t - at;
            if (at >= lesser[t] && held) {
                if (gen_safe) continue;
                add_sc -= 192;
            }
            add(a, v, 0);
        }
    }
    if (gen_minv < 2 && ep != NOSQ) {
        add_sc = 207;
        if (board[(u8)(ep + p1)] == own) add(ep + p1, ep, F_EP);
        if (board[(u8)(ep + p2)] == own) add(ep + p2, ep, F_EP);
    }
    for (u8 f = 8; f--;) {
        u8 a = (us ? 0x10 : 0x60) + f, to = last + f;
        if (board[a] != own) continue;
        add_sc = 195;
        if (!board[to]) add(a, to, QUEEN);
        for (u8 k = 0; k < 2; k++) {
            u8 q;
            to = a - (k ? p2 : p1);
            q = board[to];
            if (!q || q == OFFBOARD || COLOR(q) == us) continue;
            add_sc = 200 + 8 * TYPE(q) - PAWN;
            add(a, to, QUEEN);
        }
    }
}
#endif

NOREC USED void gen(u8 mode) {
#ifdef EVAL_STATS
    n_noisy++;                  /* generator calls */
    n_quiet += pcount[side];    /* pieces scanned */
#endif
    /* Without room (a very deep line) generate
     * nothing and flag it, so the node is not mistaken for mate or stalemate. */
    if (mtop > mv + MAX_MOVES - GEN_ROOM) {
        gen_overflow = 1;
        return;
    }
    if (mode & GEN_NOISY) gen_captures();
    if (!(mode & GEN_QUIET)) return;
    EVAL_BANK(1);
    gen_quiets();
    EVAL_BANK(king_bank);
    /* The king and rook must really be there: the capture search's make_q leaves the rights
     * alone, so inside it they can be stale (a king that moved while evading check). */
    u8 us = side, r = us ? 0x70 : 0, them = us ^ 1, k = KING | (us << 3), rk = ROOK | (us << 3);
    if (board[r + 4] != k) return;
    if (castle & (us ? 4 : 1) && board[r + 7] == rk && !board[r + 5] && !board[r + 6] && !attacked(r + 4, them) &&
        !attacked(r + 5, them))
        add_castle(r + 4, r + 6);
    if (castle & (us ? 8 : 2) && board[r] == rk && !board[r + 3] && !board[r + 2] && !board[r + 1] &&
        !attacked(r + 4, them) && !attacked(r + 3, them))
        add_castle(r + 4, r + 2);
}

/* Could m (from the hash table) be generated in this position? Hash keys can collide. */
NOREC static u8 pseudo_legal(Move m) {
    u8 from = m.from, to = m.to, fl = m.flag, p = board[from], q, t;
    if (((from | to) & 0x88) || !p || COLOR(p) != side) return 0;
    q = board[to];
    if (q && (COLOR(q) == side || TYPE(q) == KING)) return 0;
    t = TYPE(p);
    if (t == PAWN) {
        u8 fwd = side ? (u8)-16 : 16, promo = (to >> 4) == (side ? 0 : 7);
        if (!(fl & 7) != !promo) return 0;
        if (fl & F_EP) return to == ep && (to == (u8)(from + fwd - 1) || to == (u8)(from + fwd + 1));
        if (fl & F_DOUBLE)
            return (from >> 4) == (side ? 6 : 1) && to == (u8)(from + fwd + fwd) && !board[(u8)(from + fwd)] && !q;
        if (fl & F_CASTLE) return 0;
        if (to == (u8)(from + fwd)) return !q;
        if (to == (u8)(from + fwd - 1) || to == (u8)(from + fwd + 1)) return q != 0;
        return 0;
    }
    if (fl & (F_EP | F_DOUBLE | 7)) return 0;
    if (fl & F_CASTLE) {
        u8 r = side ? 0x70 : 0, them = side ^ 1, rk = ROOK | (side << 3);
        if (t != KING || from != r + 4) return 0;
        if (to == r + 6)
            return (castle & (side ? 4 : 1)) && board[r + 7] == rk && !board[r + 5] && !board[r + 6] &&
                   !attacked(r + 4, them) && !attacked(r + 5, them);
        if (to == r + 2)
            return (castle & (side ? 8 : 2)) && board[r] == rk && !board[r + 3] && !board[r + 2] &&
                   !board[r + 1] && !attacked(r + 4, them) && !attacked(r + 3, them);
        return 0;
    }
    u8 d = (u8)(to + 119 - from);
    if (!(atk_mask[d] & type_bit[t])) return 0;
    if (t == KNIGHT || t == KING) return 1;
    u8 st = (u8)atk_step[d];
    u8 x = from + st;
    while (x != to && !board[x]) x += st;
    return x == to;
}

/* ---- make / unmake ---- */
/* Set by the caller: is the side to move in check? Unless it is (or the move is a king move,
 * en passant, or starts on a line through its own king, so the piece may be pinned) a
 * pseudo-legal move cannot leave the king attacked, and make_move skips the test. */
u8 cur_in_check = 1;

#ifndef __mos__ /* make6502.s has its own */
static void make_core(u8 from, u8 to, u8 fl) {
    u8 k = usp, p = board[from], us = side, cap = board[to];
    u_from[k] = from;
    u_to[k] = to;
    u_flag[k] = fl;
    u_castle[k] = castle;
    u_ep[k] = ep;
    u_half[k] = halfmove;
    SAVE_KEY(k);
    u_mg[k] = mg;
    u_eg[k] = eg;
    u_phase[k] = phase;
    if (fl & F_EP) {
        u8 cs = us ? to + 16 : to - 16;
        cap = board[cs];
        del_piece(cs);
    } else if (cap)
        del_piece(to);
    u_cap[k] = cap;
    move_piece(from, to);
    if (fl & 7) {
        del_piece(to);
        put_piece(to, (fl & 7) | (us << 3));
    } else if (fl & F_CASTLE) {
        if (to == from + 2) move_piece(from + 3, from + 1);
        else move_piece(from - 4, from - 1);
    }
    key ^= zob_castle[castle];
    castle &= castle_mask[from] & castle_mask[to];
    key ^= zob_castle[castle];
    if (ep != NOSQ) key ^= zob_ep[ep & 7];
    ep = NOSQ;
    if (fl & F_DOUBLE) {
        ep = (from + to) >> 1;
        key ^= zob_ep[ep & 7];
    }
    halfmove = (cap || TYPE(p) == PAWN) ? 0 : halfmove + 1;
    side ^= 1;
    key ^= ZOB_SIDE;
    usp++;
    hply++;
    NOTE_REP();
}
#endif

#ifdef __mos__
u8 make_checked(u8 from, u8 to, u8 fl, u8 chk); /* make6502.s, which tests a move first */
NOREC u8 make_move(Move m) { return make_checked(m.from, m.to, m.flag, cur_in_check); }
#else
/* After make_core: was the move legal? If so, note in u_check whether it gives check.
 * full: test the king against every attacker; otherwise only a pin on the moved piece's line
 * can matter. */
static u8 finish_make(u8 full) {
    u8 k = usp - 1, us = side ^ 1, from = u_from[k];
    if (full ? attacked(plist[us][0], side) : opened(plist[us][0], from, side)) return 0;
    if (which_set() != king_set) king_setup();
    u_check[k] = gives_check(from, u_to[k], u_flag[k]);
    return 1;
}
u8 make_move(Move m) {
    u8 full = cur_in_check || TYPE(board[m.from]) == KING || (m.flag & F_EP);
    make_core(m.from, m.to, m.flag);
    if (finish_make(full)) return 1;
    unmake_move();
    return 0;
}

void unmake_move(void) {
    usp--;
    hply--;
    u8 k = usp, from = u_from[k], to = u_to[k], fl = u_flag[k], us, cap = u_cap[k];
    side ^= 1;
    us = side;
    if (fl & 7) {
        raw_del(to);
        raw_put(to, PAWN | (us << 3));
    }
    raw_move(to, from);
    if (fl & F_CASTLE) {
        if (to == from + 2) raw_move(from + 1, from + 3);
        else raw_move(from - 1, from - 4);
    }
    if (cap) raw_put((fl & F_EP) ? (us ? to + 16 : to - 16) : to, cap);
    king_set = which_set();
    castle = u_castle[k];
    ep = u_ep[k];
    halfmove = u_half[k];
    KEY_BACK(k);
    mg = u_mg[k];
    eg = u_eg[k];
    phase = u_phase[k];
}
#endif

static u8 usp_m(void) { return usp; }

NOREC USED void make_null(void) {
    u_check[usp] = 0; /* we only pass when not in check, and passing gives none */
    u8 k = usp;
    u_to[k] = 0xFF; /* no piece moved (see structure_changed) */
    u_cap[k] = u_flag[k] = 0;
    u_ep[k] = ep;
    u_half[k] = halfmove;
    SAVE_KEY(k);
    if (ep != NOSQ) key ^= zob_ep[ep & 7];
    ep = NOSQ;
    halfmove = 0; /* repetition checks stop here */
    side ^= 1;
    key ^= ZOB_SIDE;
    usp++;
#ifdef __mos__
    keep_totals();
#endif
    hply++;
    NOTE_REP();
}

NOREC USED void unmake_null(void) {
    usp--;
    hply--;
    u8 k = usp;
    side ^= 1;
    ep = u_ep[k];
    halfmove = u_half[k];
    KEY_BACK(k);
}

#ifndef __mos__
static u8 is_repetition(void) { /* 4 plies back is the first that can be the same */
    for (u16 i = 4; i <= halfmove && i <= hply; i += 2)
        if (rep_lo[hply - i] == (u8)key && rep_hi[hply - i] == (u8)(key >> 8)) return 1;
    return 0;
}
#endif

/* ---- setup ---- */
void new_game(void);
static const char *const start_fen = "rnbqkbnr/pppppppp/8/8/8/8/PPPPPPPP/RNBQKBNR w KQkq - 0 1";

COLD u8 set_fen(const char *f) {
    static const char pieces[] = "PNBRQKpnbrqk";
    u8 r = 7, c = 0, i, pass;
    for (u16 i = 0; i < 256; i++) board[i] = (i & 0x88) ? OFFBOARD : EMPTY;
#ifdef __mos__
    memset(board_guard, OFFBOARD, sizeof board_guard);
#endif
    pcount[0] = pcount[1] = 0;
#ifndef __mos__
    nqueen[0] = nqueen[1] = 0;
#endif
    key = 0;
    mg = eg = 0;
    phase = 0;
    const char *s0 = f;
    for (pass = 0; pass < 2; pass++) { /* kings first: they stay at plist[c][0] */
        f = s0;
        r = 7;
        c = 0;
        for (; *f && *f != ' '; f++) {
            if (*f == '/') {
                if (r == 0) return 0;
                r--;
                c = 0;
            } else if (*f >= '1' && *f <= '8')
                c += *f - '0';
            else {
                for (i = 0; i < 12 && pieces[i] != *f; i++)
                    ;
                if (i == 12 || c > 7) return 0;
                u8 p = (i % 6 + 1) | (i >= 6 ? BLACK_BIT : 0);
                if ((TYPE(p) == KING) == (pass == 0)) put_piece(r * 16 + c, p);
                c++;
            }
        }
    }
    if (pcount[0] < 1 || pcount[1] < 1 || TYPE(board[plist[0][0]]) != KING || TYPE(board[plist[1][0]]) != KING)
        return 0;
    king_setup();
    if (*f) f++;
    side = *f == 'b';
    while (*f && *f != ' ') f++;
    if (*f) f++;
    castle = 0;
    for (; *f && *f != ' '; f++)
        castle |= *f == 'K' ? 1 : *f == 'Q' ? 2 : *f == 'k' ? 4 : *f == 'q' ? 8 : 0;
    if (*f) f++;
    ep = NOSQ;
    if (f[0] >= 'a' && f[0] <= 'h' && f[1] >= '1' && f[1] <= '8') ep = (f[1] - '1') * 16 + f[0] - 'a';
    while (*f && *f != ' ') f++;
    if (*f) f++;
    halfmove = 0;
    while (*f >= '0' && *f <= '9') halfmove = halfmove * 10 + (*f++ - '0');
    key ^= zob_castle[castle];
    if (ep != NOSQ) key ^= zob_ep[ep & 7];
    if (side) key ^= ZOB_SIDE;
    usp = 0;
    hply = 0;
    NOTE_REP();
#ifdef __mos__
    keep_totals();
#endif
    return 1;
}

#ifndef ENGINE_NES
/* The position as FEN (the fullmove number is not tracked: 1). For tools only. */
void get_fen(char *o) {
    static const char pc[] = " PNBRQK  pnbrqk";
    for (s8 r = 7; r >= 0; r--) {
        u8 empty = 0;
        for (u8 f = 0; f < 8; f++) {
            u8 p = board[r * 16 + f];
            if (!p) { empty++; continue; }
            if (empty) *o++ = '0' + empty;
            empty = 0;
            *o++ = pc[p];
        }
        if (empty) *o++ = '0' + empty;
        if (r) *o++ = '/';
    }
    *o++ = ' ';
    *o++ = side ? 'b' : 'w';
    *o++ = ' ';
    if (!castle) *o++ = '-';
    if (castle & 1) *o++ = 'K';
    if (castle & 2) *o++ = 'Q';
    if (castle & 4) *o++ = 'k';
    if (castle & 8) *o++ = 'q';
    *o++ = ' ';
    if (ep == NOSQ) *o++ = '-';
    else {
        *o++ = 'a' + (ep & 7);
        *o++ = '1' + (ep >> 4);
    }
    *o++ = ' ';
    if (halfmove >= 100) *o++ = '0' + halfmove / 100;
    if (halfmove >= 10) *o++ = '0' + halfmove / 10 % 10;
    *o++ = '0' + halfmove % 10;
    *o++ = ' ';
    *o++ = '1';
    *o = 0;
}
#endif

COLD void move_str(Move m, char *o) {
    o[0] = 'a' + (m.from & 7);
    o[1] = '1' + (m.from >> 4);
    o[2] = 'a' + (m.to & 7);
    o[3] = '1' + (m.to >> 4);
    o[4] = (m.flag & 7) ? " pnbrqk"[m.flag & 7] : 0;
    o[5] = 0;
}

COLD u8 parse_move(const char *s, Move *out) {
    Move *base = mtop;
    gen(GEN_ALL);
    u8 found = 0;
    for (Move *q = base; q < mtop && !found; q++) {
        char b[6];
        move_str(*q, b);
        u8 k = 0;
        while (b[k] && b[k] == s[k]) k++;
        cur_in_check = 1;
        if (!b[k] && (s[k] == 0 || s[k] == ' ' || s[k] == '\n' || s[k] == '\r') && make_move(*q)) {
            unmake_move();
            *out = *q;
            found = 1;
        }
    }
    mtop = base;
    return found;
}

/* ---- moves for people ---- */
/* How many legal moves are there, up to `most`? Generates above mtop, which stays. (1 if there is no
 * room to tell.) */
COLD u8 legal_moves(u8 most) {
    Move *base = mtop;
    u8 found = 0;
    if (base > mv + MAX_MOVES - GEN_ROOM) return 1;
    gen(GEN_ALL);
    for (Move *q = base; q < mtop && found < most; q++) {
        cur_in_check = 1;
        if (make_move(*q)) {
            unmake_move();
            found++;
        }
    }
    mtop = base;
    return found;
}

/* The move between two squares, if it is legal; a pawn becomes a queen. */
COLD u8 legal_move(u8 from, u8 to, Move *m) {
    u8 t = TYPE(board[from]), k = from ^ to;
    m->from = from;
    m->to = to;
    m->flag = 0;
    if (t == PAWN) {
        if (k == 0x20) m->flag = F_DOUBLE; /* ranks 2 to 4, 7 to 5 */
        else if (to == ep) m->flag = F_EP;
        else if (to < 8 || to >= 0x70) m->flag = QUEEN;
    } else if (t == KING && (k == 2 || k == 6)) /* e to g, c: 4 ^ 6, 4 ^ 2 */
        m->flag = F_CASTLE;
    cur_in_check = 1;
    if (!pseudo_legal(*m) || !make_move(*m)) return 0;
    unmake_move();
    return 1;
}

/* The legal move m, not made yet, as in chess books (at most 7 characters): Nf3, R1e2, exd8=Q+, O-O#.
 * It can be called between the root's moves of a search: it only makes moves and takes them back. */
COLD void san(Move m, char *o) {
    static const char letter[] = " PNBRQK";
    u8 p = board[m.from], file = 'a' + (m.from & 7);
    if (m.flag & F_CASTLE) {
        *o++ = 'O', *o++ = '-', *o++ = 'O';
        if (!(m.to & 4)) *o++ = '-', *o++ = 'O';
    } else {
        u8 takes = board[m.to] || (m.flag & F_EP), others = 0;
        if (TYPE(p) == PAWN) {
            if (takes) *o++ = file;
        } else {
            *o++ = letter[TYPE(p)];
            /* which of the same pieces could go there too? (Bit 1: one on the same file, 2: rank.) */
            for (u8 i = 1; i < pcount[side]; i++) {
                u8 s = plist[side][i], d = s ^ m.from;
                Move x;
                if (d && board[s] == p && legal_move(s, m.to, &x)) others |= 1 | (d & 7 ? 0 : 2) | (d & 0x70 ? 0 : 4);
            }
            if (others & 4 || others == 1) *o++ = file;
            if (others & 2) *o++ = '1' + (m.from >> 4);
        }
        if (takes) *o++ = 'x';
        *o++ = 'a' + (m.to & 7);
        *o++ = '1' + (m.to >> 4);
        if (m.flag & 7) *o++ = '=', *o++ = letter[m.flag & 7];
    }
    cur_in_check = 1;
    if (make_move(m)) {
        if (in_check()) *o++ = legal_moves(1) ? '+' : '#';
        unmake_move();
    }
    *o = 0;
}

COLD u8 set_position(const char *line) {
#ifdef ENGINE_NES
    mtop = mv + 160; /* the text is in the first 635 bytes (nes_main.c) */
#endif
    while (*line == ' ') line++;
    if (!strncmp(line, "startpos", 8)) {
        set_fen(start_fen);
        line += 8;
    } else if (!strncmp(line, "fen ", 4)) {
        if (!set_fen(line + 4)) return 0;
        const char *mvs = strstr(line, " moves");
        line = mvs ? mvs : line + strlen(line);
    } else
        return 0;
    while (*line == ' ') line++;
    if (strncmp(line, "moves", 5)) return 1;
    line += 5;
    for (;;) {
        while (*line == ' ') line++;
        if (!*line || *line == '\n' || *line == '\r') return 1;
        Move m;
        if (!parse_move(line, &m)) return 0;
        play_move(m);
        while (*line && *line != ' ') line++;
    }
}

u8 play_move(Move m) {
    cur_in_check = 1;
    if (!make_move(m)) return 0;
    usp = 0; /* a game move is never unmade: keep only its key */
#ifdef __mos__
    keep_totals();
#endif
    if (hply >= MAX_REP - MAX_UNDO - 2) { /* very long game: keep the last 100 keys */
        memmove(rep_lo, rep_lo + hply - 100, 101);
        memmove(rep_hi, rep_hi + hply - 100, 101);
        hply = 100;
    }
    return 1;
}

#ifdef HOST_TEST
u32 chk_errors;
u32 chk_test(u8 depth) {
    Move *base = mtop, *q;
    u32 n = 0;
    gen(GEN_ALL);
    for (q = base; q < mtop; q++) {
        cur_in_check = 1;
        if (!make_move(*q)) continue;
        if (u_check[usp - 1] != attacked(plist[side][0], side ^ 1)) chk_errors++;
        n += depth > 1 ? chk_test(depth - 1) : 1;
        unmake_move();
    }
    mtop = base;
    return n;
}
/* pseudo_legal must accept exactly the moves gen(GEN_ALL) produces. Checks every move
 * generated here, and every move generated at the two ancestors (mostly not legal here). */
static Move pl_pool[512];
static u16 pl_n;
u32 pl_errors;
u32 pl_test(u8 depth) {
    Move *base = mtop, *q;
    u32 n = 0;
    gen(GEN_ALL);
    for (q = base; q < mtop; q++)
        if (!pseudo_legal(*q)) pl_errors++;
    for (u16 j = 0; j < pl_n; j++) {
        u8 found = 0;
        for (q = base; q < mtop && !found; q++) found = same(*q, pl_pool[j]);
        if (pseudo_legal(pl_pool[j]) != found) pl_errors++;
    }
    u16 saved = pl_n;
    for (q = base; q < mtop && pl_n < 512; q++) pl_pool[pl_n++] = *q;
    for (q = base; q < mtop; q++) {
        cur_in_check = 1;
        if (!make_move(*q)) continue;
        n += depth > 1 ? pl_test(depth - 1) : 1;
        unmake_move();
    }
    pl_n = saved;
    mtop = base;
    return n;
}
#endif

/* ---- perft ---- */
COLD u32 perft(u8 depth) {
    Move *base = mtop;
    u32 n = 0;
    u8 chk = in_check();
    gen(GEN_ALL);
    for (Move *q = base; q < mtop; q++) {
        cur_in_check = chk;
        if (!make_move(*q)) continue;
        n += depth > 1 ? perft(depth - 1) : 1;
        unmake_move();
    }
    mtop = base;
    return n;
}

/* ---- evaluation ---- */
static u8 kdist(u8 a, u8 b) {
    s8 df = (a & 7) - (b & 7), dr = (a >> 4) - (b >> 4);
    if (df < 0) df = -df;
    if (dr < 0) dr = -dr;
    return df > dr ? df : dr;
}

/* Steps from the centre, 0 to 6 */
static u8 edge(u8 s) {
    u8 f = s & 7, r = s >> 4;
    return (f < 4 ? 3 - f : f - 4) + (r < 4 ? 3 - r : r - 4);
}

/* Lone king against mating material: push it to the edge (to a corner of the bishop's colour
 * with bishop and knight) and bring the kings together. Strong side's view. */
static s16 mop_up(u8 strong) {
    u8 lk = plist[strong ^ 1][0], wk = plist[strong][0], f = lk & 7, r = lk >> 4;
    u8 heavy = 0, bish = 0, knights = 0, bsq = 0, nsq = 0;
    for (u8 i = 1; i < pcount[strong]; i++) {
        u8 s = plist[strong][i], t = TYPE(board[s]);
        if (t == QUEEN || t == ROOK) heavy = 1;
        else if (t == BISHOP) {
            bish++;
            bsq = s;
        } else if (t == KNIGHT) {
            knights++;
            nsq = s;
        }
    }
    if (!heavy && bish + knights < 2) return 0; /* no mating material (KPK and the like) */
    u8 near = 7 - kdist(wk, lk);
    if (!heavy && pcount[strong] == 3 && bish == 1 && knights == 1) {
        u8 dark = (((bsq & 7) + (bsq >> 4)) & 1) == 0;
        u8 d1 = dark ? f + r : f + (7 - r), d2 = 14 - d1, corner = d1 < d2 ? d1 : d2;
        return 600 + 120 * (7 - corner) + 40 * near + 15 * (7 - kdist(nsq, lk));
    }
    return 400 + 30 * edge(lk) + 20 * near;
}

/* A king with one piece against at least a rook's worth more and no pawns: the same push, or queen
 * against rook or minor piece makes no progress. White's view; 0 without a rule. */
static s16 drive(void) {
    u8 w = 0, t, p;
    if (pcount[0] != 2 || (pcount[1] == 2 && phase <= (u8)(2 * phase_inc[TYPE(board[plist[0][1]])]))) w = 1;
    t = TYPE(board[plist[w][1]]);
    p = phase_inc[t];
    if (t == PAWN || phase < (u8)(p + p + 2)) return 0;
    u8 lk = plist[w][0];
    w ^= 1;
    for (u8 i = pcount[w]; --i;)
        if (TYPE(board[plist[w][i]]) == PAWN) return 0;
    s16 v = 25 * edge(lk) + 20 * (7 - kdist(plist[w][0], lk));
    return w ? -v : v;
}

/* Search constants, in params.h; a TUNE build (PC only) makes them UCI options for
 * tools/spsa.py. Tuned at equal 6502 time. */
#ifdef TUNE
#define P(name, def, lo, hi) s16 name = def;
#include "params.h"
#undef P
#define RFP(d) (t_Rfp * (d))
#define FUT(d) (t_Fut * (d))
#define LMP(d) ((d) == 1 ? t_Lmp1 : (d) == 2 ? t_Lmp2 : t_Lmp3)
#else
#define P(name, def, lo, hi) enum { name = def };
#include "params.h"
#undef P
/* margins by depth as tables, a byte each: the 6502 has no multiply, nor 16-bit indexing */
#define BYTES(t, f) {f(t, 0), f(t, 1), f(t, 2), f(t, 3), f(t, 4)}
#define LOW(t, d) (u8)((t) * (d))
#define HIGH(t, d) (u8)((t) * (d) >> 8)
const u8 rfp_lo[5] = BYTES(t_Rfp, LOW), rfp_hi[5] = BYTES(t_Rfp, HIGH);
const u8 fut_lo[5] = BYTES(t_Fut, LOW), fut_hi[5] = BYTES(t_Fut, HIGH);
const u8 lmp_count[4] = {0, t_Lmp1, t_Lmp2, t_Lmp3};
#define RFP(d) (s16)(rfp_lo[(u8)(d)] | (u16)rfp_hi[(u8)(d)] << 8)
#define FUT(d) (s16)(fut_lo[(u8)(d)] | (u16)fut_hi[(u8)(d)] << 8)
#define LMP(d) lmp_count[(u8)(d)]
#endif
#define RFP_DEPTH 4
#define FUT_DEPTH 2
#define LAZY_MARGIN t_Lazy

s16 emg ZP, eeg ZP; /* the eval being built: middlegame and endgame, White's view */
#define TERM(m, e) do { if (c) { emg -= (m); eeg -= (e); } else { emg += (m); eeg += (e); } } while (0)

u8 files[2] ZP; /* files with pawns, a bit each */
#ifndef __mos__ /* eval6502.s has all this: eval_pieces6502 and eval_structure6502 */
static const u8 file_bit[8] = {1, 2, 4, 8, 16, 32, 64, 128};
static const u8 adj_files[8] = {2, 5, 10, 20, 40, 80, 160, 64};
/* Row (square & 0x70) of the pawn on each file that is furthest back from the other side's view:
 * Black's highest, White's lowest. By file + 1, with empty borders. */
u8 bmax[10], wmin[10];
u8 pawn_list[16], passed[16], n_passed; /* scratch; passed: square, bit 7 if black */
#define EV(i) TERM(ev_mg[i], ev_eg[i])
#define EVW(i) emg += ev_mg[i]; eeg += ev_eg[i]
#define EVB(i) emg -= ev_mg[i]; eeg -= ev_eg[i]
static void pawn_files(void) {
    for (u8 i = 0; i < 10; i++) { bmax[i] = 0; wmin[i] = 0xFF; }
    files[0] = files[1] = 0;
    for (u8 i = pcount[0]; --i;) {
        u8 s = plist[0][i];
        if (board[s] != PAWN) continue;
        u8 f = s & 7, b = file_bit[f], r = s & 0x70;
        if (files[0] & b) { EVW(EV_DOUBLED); }
        files[0] |= b;
        if (r < wmin[f + 1]) wmin[f + 1] = r;
    }
    for (u8 i = pcount[1]; --i;) {
        u8 s = plist[1][i];
        if (board[s] != (PAWN | BLACK_BIT)) continue;
        u8 f = s & 7, b = file_bit[f], r = s & 0x70;
        if (files[1] & b) { EVB(EV_DOUBLED); }
        files[1] |= b;
        if (r > bmax[f + 1]) bmax[f + 1] = r;
    }
}

static void eval_pawns(void) {
    n_passed = 0;
    for (u8 i = pcount[0]; --i;) {
        u8 s = plist[0][i];
        if (board[s] != PAWN) continue;
        u8 f = s & 7, rr = s >> 4, r = s & 0x70;
        if (!(files[0] & adj_files[f])) { EVW(EV_ISOLATED); }
        else {
            if (rr > 1 && (board[(u8)(s - 17)] == PAWN || board[(u8)(s - 15)] == PAWN)) { EVW(EV_SUPPORTED + rr); }
            if (board[(u8)(s - 1)] == PAWN || board[(u8)(s + 1)] == PAWN) { EVW(EV_PHALANX + rr); }
        }
        if (bmax[f] <= r && bmax[f + 1] <= r && bmax[f + 2] <= r) passed[n_passed++] = s;
    }
    for (u8 i = pcount[1]; --i;) {
        u8 s = plist[1][i];
        if (board[s] != (PAWN | BLACK_BIT)) continue;
        u8 f = s & 7, rr = 7 - (s >> 4), r = s & 0x70;
        if (!(files[1] & adj_files[f])) { EVB(EV_ISOLATED); }
        else {
            if (rr > 1 && (board[(u8)(s + 17)] == (PAWN | BLACK_BIT) || board[(u8)(s + 15)] == (PAWN | BLACK_BIT))) { EVB(EV_SUPPORTED + rr); }
            if (board[(u8)(s - 1)] == (PAWN | BLACK_BIT) || board[(u8)(s + 1)] == (PAWN | BLACK_BIT)) { EVB(EV_PHALANX + rr); }
        }
        if (wmin[f] >= r && wmin[f + 1] >= r && wmin[f + 2] >= r) passed[n_passed++] = s | 0x80;
    }
}

static void eval_shelter(void) {
    for (u8 c = 0; c < 2; c++) {
        u8 k = plist[c][0], own = c ? (PAWN | BLACK_BIT) : PAWN;
        for (u8 j = 0; j < 3; j++) {
            u8 s = (u8)(k + j - 1);
            if (s & 0x88) continue;
            u8 a = c ? s - 16 : s + 16, b = c ? s - 32 : s + 32;
            if (board[a] == own) EV(EV_SHIELD1);
            else if (!(b & 0x88) && board[b] == own) EV(EV_SHIELD2);
            if (!(files[c] & file_bit[s & 7])) EV(EV_KFILE);
        }
    }
}

static void eval_structure6502(void) {
    pawn_files();
    eval_pawns();
    eval_shelter();
}

NOREC static __attribute__((noinline)) void eval_passed(u8 s, u8 c, u8 rr) {
    u8 stop = c ? s - 16 : s + 16, dk = kdist(stop, plist[c][0]), de = kdist(stop, plist[c ^ 1][0]);
    s16 m = w_passed_mg[rr], e = w_passed_eg[rr];
    s16 k = w_passed_ownk_mg[rr], l = w_passed_ownk_eg[rr];
    for (; dk; dk--) { m += k; e += l; }
    k = w_passed_enemyk_mg[rr];
    l = w_passed_enemyk_eg[rr];
    for (; de; de--) { m += k; e += l; }
    if (board[stop]) { m += w_passed_blocked_mg[rr]; e += w_passed_blocked_eg[rr]; }
    TERM(m, e);
}

/* Is s attacked by a pawn of colour c? */
#define PAWN_HITS(s, c) ((c) ? (board[(u8)((s) + 15)] == (PAWN | BLACK_BIT) || board[(u8)((s) + 17)] == (PAWN | BLACK_BIT)) \
                             : (board[(u8)((s) - 15)] == PAWN || board[(u8)((s) - 17)] == PAWN))

#endif
/* Pawn structure and king shelter change only when a pawn or king does, so a position shares
 * them with its parent and siblings otherwise: pk_ix[ply + 1] is the entry it uses. */
u8 pk_ix[MAX_PLY + 1], pk_ok[MAX_PLY + 1];
u8 pk_files[2][MAX_PLY + 1];
/* 16-bit values by ply as two byte arrays: one 8-bit index on the 6502, no pointer */
typedef struct { u8 lo[MAX_PLY + 1], hi[MAX_PLY + 1]; } Plies16;
#define GET16(a, i) ((s16)((a).lo[i] | (u16)(a).hi[i] << 8))
#define SET16(a, i, v) do { u16 v_ = (u16)(v); (a).lo[i] = (u8)v_; (a).hi[i] = (u8)(v_ >> 8); } while (0)
#ifdef __mos__
u8 ev_mul[3] ZP, st_zp[5] ZP; /* the assembly's own, here so that the compiler counts them */
extern u8 mat_known[16]; /* eval6502.s: KINDS */
u8 pk_dl[MAX_PLY + 1], pk_dh[MAX_PLY + 1], pk_el[MAX_PLY + 1], pk_eh[MAX_PLY + 1]; /* middlegame - endgame, endgame */
#else
static Plies16 pk_mg, pk_eg;
#endif

#ifndef __mos__
static u8 structure_changed(void) {
    u8 k = usp - 1, t = TYPE(board[u_to[k]]);
    return t == PAWN || t == KING || TYPE(u_cap[k]) == PAWN || (u_flag[k] & 7);
}
#endif

#define NOINLINE __attribute__((noinline))
#ifndef __mos__
NOREC static NOINLINE void compute_structure(u8 i) {
#ifdef EVAL_STATS
    n_pk++;
#endif
    emg = eeg = 0;
    eval_structure6502();
    while (n_passed) {
        u8 q = passed[--n_passed], c = q >> 7;
        q &= 0x77;
        eval_passed(q, c, c ? 7 - (q >> 4) : q >> 4);
    }
    pk_files[0][i] = files[0];
    pk_files[1][i] = files[1];
    SET16(pk_mg, i, emg);
    SET16(pk_eg, i, eeg);
    pk_ok[i] = 1;
}

/* emg and eeg = pawn structure and shelter */
NOREC static void eval_structure(u8 i) {
    if (!pk_ok[i]) compute_structure(i);
    emg = GET16(pk_mg, i);
    eeg = GET16(pk_eg, i);
    files[0] = pk_files[0][i];
    files[1] = pk_files[1][i];
}

/* Knights to queens: mobility, threats, and each type's own terms. */
static void eval_pieces(void) {
    static const u8 mob_base[5] = {0, 0, EV_N, EV_B, EV_R};
    for (u8 c = 0; c < 2; c++) {
        u8 bishops = 0;
        for (u8 i = 1; i < pcount[c]; i++) {
            u8 from = plist[c][i], t = TYPE(board[from]), n = 0;
            if (t == PAWN) continue;
            const u8 *dirs = t == KNIGHT ? kn_off : kg_off;
            u8 k = t == ROOK ? 4 : 0, end = t == BISHOP ? 4 : t == QUEEN ? 0 : 8;
            for (; k < end; k++) {
                u8 d = dirs[k], s = from, q;
                do {
                    s += d;
                    q = board[s];
                    if (q == OFFBOARD) break;
                    if (q) {
                        if (COLOR(q) == c) break;
                        if (t <= BISHOP && (TYPE(q) == ROOK || TYPE(q) == QUEEN)) EV(EV_TMINOR + TYPE(q) - ROOK);
                    }
                    n++;
                } while (!q && t != KNIGHT);
            }
            if (t != QUEEN) EV(mob_base[t] + n); /* a queen's costs more time than it is worth */
            if (PAWN_HITS(from, c ^ 1)) EV(EV_TPAWN + t - KNIGHT);
            if (t == ROOK) {
                u8 b = file_bit[from & 7];
                if (!(files[c] & b)) {
                    if (files[c ^ 1] & b) EV(EV_RSEMI);
                    else EV(EV_ROPEN);
                }
            } else if (t == BISHOP && ++bishops == 2)
                EV(EV_PAIR);
        }
    }
}
#endif /* not __mos__ */

/* eval_window (qs6502.s) does the same with tables.
 * Blend emg and eeg by phase and view from the side to move: eg + (mg - eg) * weight, with
 * the weight in 16ths and shift-adds (the 6502 has no multiply). */
/* emg and eeg weighted by phase, from the side to move's view, plus its tempo bonus */
static s16 blend_diff(s16 d) { return d > 2047 ? 2047 : d < -2048 ? -2048 : d; }
static s16 blend6502(u8 w) {
    s16 d = blend_diff(emg - eeg), r = 0;
    for (; w; w--) r += d;
    return eeg + (r >> 4);
}
static s16 blend(void) {
    u8 ph = phase > 24 ? 24 : phase;
    s16 v = blend6502(phase16[ph]);
    return (side ? -v : v) + tempo16[ph];
}

/* What the terms beyond the tables were worth at each ply's position (White's view, blended). A
 * node starts from its parent's correction, which one move rarely changes much, and works the
 * terms out only when that estimate is within LAZY_MARGIN of the window. */
Plies16 corr; /* [ply + 1] */

/* One side has at most one man besides its king: 1 and *v set if the position has a special score. */
NOREC NOINLINE USED u8 eval_bare(s16 *v) {
    u8 nw = pcount[0], nb = pcount[1];
    if (nw + nb <= 3) { /* KK, KNK, KBK: draws; KPK and KRK, KQK fall through */
        u8 c = nw == 2 ? 0 : 1;
        u8 t = nw + nb == 3 ? TYPE(board[plist[c][1]]) : 0;
        if (nw + nb == 2 || t == KNIGHT || t == BISHOP) {
            *v = 0;
            return 1;
        }
    }
    s16 m = nb == 1 ? mop_up(0) : nw == 1 ? -mop_up(1) : drive();
    if (!m) return 0;
    emg = mg + m; /* the tables and the mating term are enough */
    eeg = eg + m;
    *v = blend();
    return 1;
}

s16 ev_alpha ZP, ev_beta ZP; /* the window of the evaluation under way */
#ifndef __mos__
/* What the pieces of both sides are worth with these pawns and against each other, beyond the tables: White's view. */
static s16 material(void) {
    u8 code[2] = {0, 0}, pawns[2];
    for (u8 c = 0; c < 2; c++) {
        for (u8 i = 1; i < pcount[c]; i++) {
            u8 t = TYPE(board[plist[c][i]]);
            if (t != PAWN) code[c] += t == ROOK ? 8 : t == QUEEN ? 64 : 1;
        }
        pawns[c] = pcount[c] - 1 - mat_count[code[c]];
        if (pawns[c] > 7) pawns[c] = 7;
    }
    u8 w = mat_row[code[0]], b = mat_row[code[1]];
    return mat_own[w | pawns[0]] + mat_opp[w | pawns[1]] - mat_own[b | pawns[1]] - mat_opp[b | pawns[0]] + 2 * matm[w * 4 + (b >> 3)];
}

/* The terms beyond the tables: v is the tables' score, the result the whole one. Sums sixteenths:
 * those the tables' blend lost, pawn structure and shelter, then the pieces (these in 16 bits). */
static s16 eval_terms(s16 v, u8 ply) {
    u8 w = phase16[phase > 24 ? 24 : phase];
    s16 d = blend_diff(mg - eg);
#ifdef EVAL_STATS
    n_full++;
#endif
    eval_structure(pk_ix[ply + 1]);
    int32_t t = ((d * w) & 15) + 16 * eeg + w * blend_diff(emg - eeg);
    emg = eeg = 0;
    eval_pieces();
    s16 c = (t + (s16)(16 * eeg + w * (emg - eeg))) >> 4;
    c += material();
    SET16(corr, ply + 1, c);
    return side ? v - c : v + c;
}
#endif

/* Arguments in fixed places: as parameters they had to be kept in callee-saved registers across
 * blend(), and saving those was half the cost of the function. */
u8 ev_ply ZP, ev_full ZP;
#ifdef __mos__
s16 eval_window(void); /* qs6502.s */
#else
NOREC static NOINLINE s16 eval_window(void) {
    s16 v;
    u8 i = ev_ply;
#ifdef EVAL_STATS
    n_eval++;
#endif
    corr.lo[i + 1] = corr.lo[i];
    corr.hi[i + 1] = corr.hi[i];
    if (i && !structure_changed())
        pk_ix[i + 1] = pk_ix[i];
    else {
        pk_ix[i + 1] = i + 1;
        pk_ok[i + 1] = 0;
    }
    if (pcount[0] <= 2 || pcount[1] <= 2)
        if (eval_bare(&v)) return v;
    emg = mg;
    eeg = eg;
    v = blend();
    s16 est = GET16(corr, ev_ply);
    est = side ? v - est : v + est;
    if (!ev_full || est - LAZY_MARGIN >= ev_beta || est + LAZY_MARGIN <= ev_alpha) return est;
    return eval_terms(v, ev_ply);
}
#endif

static inline s16 evaluate_w(s16 alpha, s16 beta, u8 ply, u8 full) {
    ev_alpha = alpha;
    ev_beta = beta;
    ev_ply = ply;
    ev_full = full;
    return eval_window();
}

s16 evaluate(void) { return evaluate_w(-32000 + LAZY_MARGIN, 32000 - LAZY_MARGIN, 0, 1); }

/* ---- search ---- */
/* Two entries for each low byte of the key, which indexes them directly: a 256-byte page per byte of
 * an entry. Besides the page `lock`, bits not needed otherwise hold more of the key: two each in from
 * and to (LOCK_SQ) and one in db, whose rest is the depth (15 at most, TT_DEPTH), the search that
 * stored it (one bit, tt_age) and the bound. A move's flag is worked out from the move. */
#define B_EXACT 1
#define B_LOWER 2
#define B_UPPER 3
#define TT_DEPTH 15
#define TT_AGE 0x10
#define TT_LOCK 0x20
#define LOCK_SQ 0x88
typedef struct { u8 lock[256], from[256], to[256], db[256], score0[256], score1[256], corr[256]; } Hash;
Hash tt0 BIGRAM, tt1 BIGRAM;
u8 tt_age BIGRAM;
#define KEY2 ((u8)(key >> 16))
#define TT_HIT(t, k) (t.lock[k] == (u8)(key >> 8) && !((t.from[k] ^ KEY2) & LOCK_SQ) && \
                      !((t.to[k] ^ (u8)(KEY2 << 1)) & LOCK_SQ) && !((t.db[k] ^ KEY2) & TT_LOCK))
Move killers[MAX_PLY][2];
Move root_best;
#define INF 32000

static u8 same(Move a, Move b) { return a.from == b.from && a.to == b.to && a.flag == b.flag; }

#ifndef __mos__ /* the 6502 generator scores as it goes */
static void score_quiets(Move *ml, u8 n) {
    for (; n--; ml++) ml->sc = quiet_score(ml->from, ml->to, ml->flag);
}
#endif

/* Swap the best-scored of the n moves from p on into p. */
#ifdef __mos__
void pick(Move *p, u8 n); /* gen6502.s */
#else
static void pick(Move *p, u8 n) {
    u8 best = 0;
    for (u8 j = 1; j < n; j++)
        if (p[j].sc > p[best].sc) best = j;
    Move t = *p;
    *p = p[best];
    p[best] = t;
}
#endif

#ifndef TIME_MASK
#define TIME_MASK 255 /* nodes between time checks, minus 1 (the NES build checks more often) */
#endif
NOREC static u8 check_time(void) {
    if (!(++nodes & TIME_MASK) && time_up(0)) search_stop = 1;
    return search_stop;
}

#ifndef __mos__
static const s16 victim_value[7] = {0, 100, 320, 330, 500, 900, 0};

static s16 qsearch_moves(s16 stand);
#endif

/* The 6502's own stack is 256 bytes, and a ply takes about 8 to 10 of them: a very long line stops
 * here with the static score. The margin is for the evaluation and the NMI handler. */
#ifdef __mos__
static inline u8 stack_low(void) {
    u8 s;
    __asm__ volatile("tsx" : "=x"(s));
    return s < 56;
}
#else
#define stack_low() 0
#endif

#ifdef __mos__
/* qs6502.s: the same as the C below. What it takes for granted: */
_Static_assert(LAZY_MARGIN == 78 && t_Delta == 278 && MAX_PLY == 24 && MAX_MOVES - GEN_ROOM == 192, "see qs6502.s");
#ifdef ENGINE_NES
u8 time_mask; /* nes_main.c */
#else
const u8 time_mask = TIME_MASK;
#endif
#else
/* Captures and queen promotions until the position is quiet. The side to move may stand pat
 * even in check: searching the evasions lost 20 Elo at equal time. Most calls end at the static
 * score, so that part is kept apart from the move loop and its stack frame. */
static NOINLINE s16 qsearch(s16 alpha, s16 beta, u8 ply) {
    ev_alpha = alpha;
    ev_beta = beta;
    ev_ply = ply;
    ev_full = ply < MAX_PLY - 1 && !stack_low();
    if (check_time()) return 0;
    s16 stand = eval_window();
    if (stand >= ev_beta || !ev_full) return stand;
    return qsearch_moves(stand);
}

static NOINLINE s16 qsearch_moves(s16 stand) {
    s16 alpha = ev_alpha, beta = ev_beta;
    u8 ply = ev_ply, incheck = in_check();
    if (stand > alpha) alpha = stand;
    Move *p = mtop, *base = p;
    /* Delta pruning: skip captures of victims of a type below minv, too small to lift the score
     * to alpha. The generator leaves them out; minv grows as alpha does. */
    u8 minv = 1;
    while (minv <= QUEEN && stand + victim_value[minv] + t_Delta < alpha) minv++;
    if (mtop > mv + MAX_MOVES - GEN_ROOM) return alpha; /* before the generator's filters are set */
    gen_minv = minv;
    gen_safe = 1;
#ifdef EVAL_STATS
    n_noisy++;
    n_quiet += pcount[side];
#endif
    gen_captures(); /* scored as generated */
    gen_minv = gen_safe = 0;
    for (u8 left = (u8)(mtop - p); left; left--, p++) {
        pick(p, left);
        if (!(p->flag & 7)) {
            u8 cap = board[p->to];
            if ((cap ? TYPE(cap) : PAWN) < minv) continue;
        }
        cur_in_check = incheck;
#ifdef EVAL_STATS
        n_make++;
#endif
        if (!make_move(*p)) continue;
        s16 sc = -qsearch(-beta, -alpha, ply + 1);
        unmake_move();
        if (search_stop) break;
        if (sc > alpha) {
            alpha = sc;
            if (sc >= beta) break;
            while (minv <= QUEEN && stand + victim_value[minv] + t_Delta < alpha) minv++;
        }
    }
    mtop = base;
    return alpha;
}
#endif

NOREC USED u8 has_pieces(u8 c) {
    for (u8 i = 1; i < pcount[c]; i++)
        if (TYPE(board[plist[c][i]]) != PAWN) return 1;
    return 0;
}

static const u8 hist_bonus[8] = {0, 1, 4, 9, 16, 25, 36, 40}; /* min(depth^2, 40) */

/* A node's arguments and what its entry part works out, in fixed places: search_moves (or its
 * assembly) keeps its own copies. */
s16 nm_alpha ZP, nm_beta ZP, nm_eval ZP;
s8 nm_depth ZP;
u8 nm_ply ZP, nm_null ZP, nm_check ZP;
u8 nm_maxq ZP; /* how many quiet moves to try once there is a legal move */
Move nm_ttm ZP;
#ifndef __mos__ /* search6502.s has node_head and what it calls */
static u8 nm_pv BIGRAM;

static u8 te_db BIGRAM; /* the entry tt_find found: depth and bound, score, */
static s16 te_score BIGRAM, te_corr BIGRAM; /* and the position's correction (corr) */
/* Is this position in the hash table? If so its move is in nm_ttm, the rest in te_... */
NOREC static u8 tt_find(void) {
    u8 k = (u8)key, p;
    nm_ttm.from = nm_ttm.to = nm_ttm.flag = 0;
#define TT_LOAD(t) do { \
        nm_ttm.from = t.from[k] & (u8)~LOCK_SQ; \
        nm_ttm.to = t.to[k] & (u8)~LOCK_SQ; \
        te_db = t.db[k]; \
        te_score = (s16)(t.score0[k] | (u16)t.score1[k] << 8); \
        te_corr = (s8)t.corr[k] * 4; \
    } while (0)
    if (TT_HIT(tt0, k)) TT_LOAD(tt0);
    else if (TT_HIT(tt1, k)) TT_LOAD(tt1);
    else return 0;
    p = TYPE(board[nm_ttm.from]);
    k = nm_ttm.to ^ nm_ttm.from;
    if (p == PAWN) {
        if (k == 0x20) nm_ttm.flag = F_DOUBLE; /* ranks 2 to 4, 7 to 5 */
        else if (nm_ttm.to == ep) nm_ttm.flag = F_EP;
        else if (nm_ttm.to < 8 || nm_ttm.to >= 0x70) nm_ttm.flag = QUEEN; /* others are not stored */
    } else if (p == KING && (k == 2 || k == 6)) /* e to g, c: 4 ^ 6, 4 ^ 2 */
        nm_ttm.flag = F_CASTLE;
    return 1;
}
#endif
#ifdef __mos__
/* search6502.s: node(), try_null(), search_moves() and tt_store() below, but for the C they share */
_Static_assert(MAX_PLY == 24 && MAX_MOVES == 416 && t_LmrA == 2 && t_LmrB == 7 && t_LmrC == 42 && INF == 32000 && LOSING == 100 && KILLER == 189, "see search6502.s");
_Static_assert(RFP_DEPTH == 4 && FUT_DEPTH == 2 && t_TcM > 0 && MATE == 30000, "see node_head in search6502.s");
_Static_assert(TT_DEPTH == 15 && TT_AGE == 0x10 && TT_LOCK == 0x20 && LOCK_SQ == 0x88 && B_EXACT == 1 && B_LOWER == 2 && B_UPPER == 3 &&
               offsetof(Hash, from) == 256 && offsetof(Hash, to) == 512 && offsetof(Hash, db) == 768 && offsetof(Hash, score0) == 1024 &&
               offsetof(Hash, score1) == 1280 && offsetof(Hash, corr) == 1536, "see TTFIND in search6502.s");
/* the estimate settles a node from this far below alpha and above beta, by depth (5: deeper) */
#define BELOW(d) (t_MLazy - LAZY_MARGIN + ((d) <= FUT_DEPTH ? t_Fut * (d) : 0))
#define ABOVE(d) (t_MLazy - LAZY_MARGIN + ((d) <= RFP_DEPTH ? t_Rfp * (d) : 0))
#define BYTES6(f, b) {(u8)(f(0) >> b), (u8)(f(1) >> b), (u8)(f(2) >> b), (u8)(f(3) >> b), (u8)(f(4) >> b), (u8)(f(5) >> b)}
const u8 below_lo[6] = BYTES6(BELOW, 0), below_hi[6] = BYTES6(BELOW, 8);
const u8 above_lo[6] = BYTES6(ABOVE, 0), above_hi[6] = BYTES6(ABOVE, 8);
const s16 any_score[2] = {-32000 + LAZY_MARGIN, 32000 - LAZY_MARGIN}, tc_margin = t_TcM;
u8 s_ply ZP;
s16 node6502(void);
static s16 negamax(s16 alpha, s16 beta, s8 depth, u8 ply, u8 null_ok) {
    nm_alpha = alpha;
    nm_beta = beta;
    nm_depth = depth;
    s_ply = ply;
    nm_null = null_ok;
    return node6502();
}
#else
static NOINLINE s16 search_moves(void);
static NOINLINE s16 node(void);
static inline s16 negamax(s16 alpha, s16 beta, s8 depth, u8 ply, u8 null_ok) {
    nm_alpha = alpha;
    nm_beta = beta;
    nm_depth = depth;
    nm_ply = ply;
    nm_null = null_ok;
    return node();
}
static NOINLINE s16 try_null(void);
#define NO_CUT -32767 /* try_null: search the moves */

/* The part of a node before any move is made, kept apart from the move loop and its frame:
 * most nodes end here. */
#endif
#ifndef __mos__
/* The hash table's score, if it settles a node to this depth: 1, with the score in nm_eval. */
NOREC static u8 tt_cut(void) {
    s16 ts = te_score;
    u8 b = te_db >> 6;
    if ((s8)(te_db & TT_DEPTH) < nm_depth) return 0;
    if (ts > MATE - 100) ts -= nm_ply;
    else if (ts < -MATE + 100) ts += nm_ply;
    nm_eval = ts;
    return b == B_EXACT || (b == B_LOWER ? ts >= nm_beta : ts <= nm_alpha);
}

/* What a node does before its moves: 0 if that settles it, with the score in nm_eval; 1 to search
 * them; 2 to try the null move first. */
#define DONE(v) do { nm_eval = (v); return 0; } while (0)
NOREC NOINLINE USED u8 node_head(void) {
    if (nm_ply && (halfmove >= 100 || (halfmove >= 4 && is_repetition()))) DONE(0);
    if (nm_ply >= 3 && halfmove >= 3 && nm_beta <= 0) {
        /* A draw is enough here: can we take back our last move, the other side having taken back
         * its own? Sees a perpetual check a move earlier. */
        u8 k = usp;
        if (u_to[k - 1] == u_from[k - 3] && u_from[k - 1] == u_to[k - 3] && castle == u_castle[k - 3] &&
            u_ep[k - 3] == NOSQ) {
            nm_ttm.from = u_to[k - 2];
            nm_ttm.to = u_from[k - 2];
            nm_ttm.flag = 0;
            if (pseudo_legal(nm_ttm)) DONE(0);
        }
    }
    nm_check = in_check();
    if (nm_check) nm_depth++;
    if (nm_depth <= 0) DONE(qsearch(nm_alpha, nm_beta, nm_ply)); /* which counts the node */
    if (check_time()) DONE(0);
    if (nm_ply >= MAX_PLY - 1 || stack_low()) DONE(evaluate_w(nm_alpha, nm_beta, nm_ply, 0));
    nm_pv = nm_beta - 1 > nm_alpha; /* not beta - alpha > 1: that overflows a 16-bit int on the 6502 */

    u8 hit = tt_find();
    if (hit && !nm_pv && nm_ply && tt_cut()) return 0;
    if (t_TcM && hit && !nm_pv && nm_ply && !nm_check && te_score < 5000 && te_score > -5000) {
        /* a score from one ply less is good enough if it is well outside the window */
        u8 d = te_db & TT_DEPTH, b = te_db >> 6;
        if (d && d + 1 >= nm_depth) {
            if (b != B_UPPER && te_score - t_TcM >= nm_beta) DONE(te_score - t_TcM);
            if (b != B_LOWER && te_score + t_TcM <= nm_alpha) DONE(te_score + t_TcM);
        }
    }

#ifdef EVAL_STATS
    n_main++;
#endif
    if (hit && nm_ply) { /* the correction worked out when this position was stored */
        s16 c = te_corr;
        nm_eval = evaluate_w(0, 0, nm_ply, 0) + (side ? GET16(corr, nm_ply) - c : c - GET16(corr, nm_ply));
        SET16(corr, nm_ply + 1, c);
    } else if (!nm_pv && !nm_check) { /* an estimate will do if it settles the tests below and futility */
        s16 m = t_MLazy - LAZY_MARGIN;
        s16 lo = nm_alpha - m - (nm_depth <= FUT_DEPTH ? FUT(nm_depth) : 0);
        s16 hi = nm_beta + m + (nm_depth <= RFP_DEPTH ? RFP(nm_depth) : 0);
        nm_eval = evaluate_w(lo, hi, nm_ply, 1);
    } else
        nm_eval = evaluate_w(-32000 + LAZY_MARGIN, 32000 - LAZY_MARGIN, nm_ply, 1);
    if (!nm_pv && !nm_check && nm_depth <= RFP_DEPTH && nm_eval - RFP(nm_depth) >= nm_beta) return 0;
    /* How many quiet moves to try once there is a legal move: late-move pruning, or none by
     * futility. Neither depends on the move loop: here alpha only rises to cut off. */
    nm_maxq = 255;
    if (!nm_pv && !nm_check && nm_depth <= 3)
        nm_maxq = nm_depth <= FUT_DEPTH && nm_eval + FUT(nm_depth) <= nm_alpha ? 0 : LMP(nm_depth);
    return !nm_pv && !nm_check && nm_null && nm_depth >= 2 && nm_eval >= nm_beta && has_pieces(side) ? 2 : 1;
}
#endif

#ifdef __mos__
/* After the null move's search, with its score still negated in nm_eval: 1 if that is a cutoff,
 * with the node's score in nm_eval (or if the time is up). */
NOREC USED u8 null_cut(void) {
    nm_eval = -nm_eval;
    if (search_stop) {
        nm_eval = 0;
        return 1;
    }
    if (nm_eval < nm_beta) return 0;
    if (nm_eval > MATE - 100) nm_eval = nm_beta;
    return 1;
}
USED u8 ttm_ok(void) { return pseudo_legal(nm_ttm); }
/* No legal move: the score of the node, nm_eval being the static one. */
USED s16 no_moves(void) {
    if (gen_overflow) {
        gen_overflow = 0;
        return nm_eval;
    }
    return nm_check ? -MATE + nm_ply : 0;
}
#else
static NOINLINE s16 node(void) {
    u8 h = node_head();
    if (!h) return nm_eval;
    if (h == 2) {
        s16 v = try_null();
        if (v != NO_CUT) return v;
    }
    return search_moves();
}

/* The null move; restores the node's arguments, which its search overwrote. */
static NOINLINE s16 try_null(void) {
    s16 alpha = nm_alpha, beta = nm_beta, eval = nm_eval;
    s8 depth = nm_depth;
    u8 ply = nm_ply, maxq = nm_maxq;
    Move ttm = nm_ttm;
    make_null();
    s16 sc = -negamax(-beta, -beta + 1, depth - 1 - (depth > 6 ? 3 : 2), ply + 1, 0);
    unmake_null();
    if (search_stop) return 0;
    if (sc >= beta) return sc > MATE - 100 ? beta : sc;
    nm_alpha = alpha;
    nm_beta = beta;
    nm_eval = eval;
    nm_depth = depth;
    nm_ply = ply;
    nm_check = nm_pv = 0;
    nm_maxq = maxq;
    nm_ttm = ttm;
    return NO_CUT;
}
#endif

/* A quiet move (nm_ttm) cut off or raised alpha at nm_ply, nm_depth: remember it for ordering. */
NOREC NOINLINE USED void reward(void) {
    Move *m = &nm_ttm, *k = killers[nm_ply];
    u8 depth = nm_depth;
    if (!(m->from == k[0].from && m->to == k[0].to && m->flag == k[0].flag)) {
        k[1] = k[0];
        k[0] = *m;
    }
    u8 *h = &HIST(TYPE(board[m->from]), m->to);
    u8 v = *h + hist_bonus[depth > 7 ? 7 : depth];
    *h = v > 180 ? 180 : v;
}

#ifndef __mos__
u8 store_bound BIGRAM;
/* The node's result: best move nm_ttm, score nm_eval, nm_depth, nm_ply, store_bound. */
static void tt_store(void) {
    Move *m = &nm_ttm;
    s16 ts = nm_eval;
    u8 depth = nm_depth, ply = nm_ply;
    u8 k = (u8)key, second = 0, a;
    if (depth > TT_DEPTH) depth = TT_DEPTH;
    /* where: over this position's old entry, unless that is deeper; else over the entry from an older
     * search, or the shallower one */
    if (TT_HIT(tt0, k)) a = tt0.db[k];
    else if (TT_HIT(tt1, k)) {
        a = tt1.db[k];
        second = 1;
    } else {
        a = tt_age ^ TT_AGE; /* the depth plus TT_AGE if of this search */
        second = ((tt1.db[k] ^ a) & (TT_AGE | TT_DEPTH)) < ((tt0.db[k] ^ a) & (TT_AGE | TT_DEPTH));
        a = 0;
    }
    if ((a & TT_DEPTH) > depth && store_bound != B_EXACT) return;
    if (ts > MATE - 100) ts += ply;
    else if (ts < -MATE + 100) ts -= ply;
    s16 c = GET16(corr, ply + 1); /* a quarter of it, at most 127 */
    u16 ac = c < 0 ? -c : c;
    u8 q = ac >= 512 ? 127 : (u8)(ac >> 2);
    if (c < 0) q = -q;
    if ((a = m->flag & 7) && a != QUEEN) m->from = m->to = 0;
    a = KEY2;
#define TT_SET(t) do { \
        t.lock[k] = (u8)(key >> 8); \
        t.from[k] = m->from | (a & LOCK_SQ); \
        t.to[k] = m->to | ((u8)(a << 1) & LOCK_SQ); \
        t.db[k] = depth | tt_age | (a & TT_LOCK) | (u8)(store_bound << 6); \
        t.score0[k] = (u8)ts; \
        t.score1[k] = (u8)((u16)ts >> 8); \
        t.corr[k] = q; \
    } while (0)
    if (second) TT_SET(tt1);
    else TT_SET(tt0);
}

/* The special moves of gen_quiets: killers and the hash move. */
NOREC static NOINLINE void set_specials(Move *ttm, u8 ply) {
    Move *k = killers[ply];
    spec_from[0] = k[1].from;
    spec_to[0] = k[1].to;
    spec_flag[0] = k[1].flag;
    spec_from[1] = k[0].from;
    spec_to[1] = k[0].to;
    spec_flag[1] = k[0].flag;
    spec_from[2] = ttm->from;
    spec_to[2] = ttm->to;
    spec_flag[2] = ttm->flag;
}

/* Can a pawn take what has just moved to sq, itself no pawn? */
static u8 hangs(u8 sq) {
    u8 d = side ? 16 : (u8)-16, p = PAWN | (side << 3);
    return TYPE(board[sq]) != PAWN && (board[(u8)(sq + d + 1)] == p || board[(u8)(sq + d - 1)] == p);
}

static NOINLINE s16 search_moves(void) {
    s16 alpha = nm_alpha, beta = nm_beta, eval = nm_eval;
    s8 depth = nm_depth;
    u8 ply = nm_ply, check = nm_check;
    Move ttm = nm_ttm;
    /* Moves in stages: the hash move (before generating anything), then captures and queen
     * promotions, then the rest; a cutoff in an early stage saves generating the later ones.
     * Each stage's list follows the last one's, so best_move can point into any of them. The
     * losing captures, last in their stage, are left for the quiet moves', which they precede. */
    Move *b = mtop, *p, *best_move = 0;
    s16 best = -INF, orig_alpha = alpha;
    u8 legal = 0, quiets = 0, stage = 0, left = 0;
    u8 has_tt = (ttm.from | ttm.to) && pseudo_legal(ttm);
    u8 max_quiets = nm_maxq;
    if (has_tt && mtop < mv + MAX_MOVES) {
        *mtop++ = ttm;
        left = 1;
    }
    for (;; stage++) {
        u8 picks = 0; /* how many more moves to put in order */
        p = b;
        if (stage) {
            p = mtop - left; /* after any losing captures left over */
            if (stage == 1) {
                gen(GEN_NOISY); /* scored as generated */
                picks = 255;
            } else {
                if (stage == 3 || (legal && quiets >= max_quiets)) break;
                set_specials(&ttm, ply);
                gen(GEN_QUIET);
                score_quiets(p + left, (u8)(mtop - p - left));
                /* only the first few (killers and the best history), after which reductions
                 * treat them alike anyway */
                picks = 8;
            }
            left = (u8)(mtop - p);
#ifdef EVAL_STATS
            n_added += left;
#endif
        }
        for (; left; left--, p++) {
            if (picks) {
                pick(p, left);
                picks--;
                if (!p->sc) picks = 0; /* nothing but zeros left */
            }
            u8 quiet = 0;
            if (stage == 2) {
                if (legal && quiets >= max_quiets) break;
                if (p->sc == 255) continue; /* the hash move */
                quiet = !(p->flag & 7) && !board[p->to];
            } else if (!stage)
                quiet = !board[p->to] && !(p->flag & (F_EP | 7));
            else if (p->sc < LOSING)
                break;
            if (stage && !quiet && has_tt && p->to == ttm.to && p->from == ttm.from && p->flag == ttm.flag)
                continue;
            cur_in_check = check;
#ifdef EVAL_STATS
            n_make++;
#endif
            if (!make_move(*p)) continue;
            legal++;
            quiets += quiet;
            /* the first move with the full window; the others with a null window, reduced if
             * late, and again with more depth or window as long as they beat alpha */
            u8 r = 0, step = 2;
            if (legal > 1) {
                step = 1;
                if (depth >= 3 && stage == 2 && !check && legal > t_LmrA && !u_check[usp - 1]) { /* not a check */
                    r = legal > t_LmrB ? (legal > t_LmrC ? 3 : 2) : 1;
                    if (p->sc >= KILLER) r--;
                    if (hangs(p->to)) r++;
                    if (r && beta != alpha + 1) r--;
                    if (r) step = 0;
                }
            }
            s16 sc;
            for (;;) {
                sc = -negamax(step == 2 ? -beta : -alpha - 1, -alpha, depth - 1 - r, ply + 1, 1);
                if (step == 2 || sc <= alpha) break;
                r = 0;
                if (step && sc >= beta) break;
                step++;
            }
            unmake_move();
            if (search_stop) goto done;
            if (sc > best) {
                best = sc;
                best_move = p;
                if (sc > alpha) {
                    alpha = sc;
                    if (!ply) root_best = *p;
                    if (quiet) {
                        nm_ttm = *p;
                        nm_ply = ply;
                        nm_depth = depth;
                        reward();
                    }
                    if (sc >= beta) goto done;
                }
            }
        }
    }
done:
    mtop = b;
    if (search_stop) return 0;
    if (!legal) {
        if (gen_overflow) {
            gen_overflow = 0;
            return eval;
        }
        return check ? -MATE + ply : 0;
    }
    store_bound = best >= beta ? B_LOWER : best > orig_alpha ? B_EXACT : B_UPPER;
    nm_ttm = *best_move;
    if (best <= orig_alpha) { /* nothing was good: the old hash move is worth more than the least bad one */
        if (!has_tt) ttm.from = ttm.to = ttm.flag = 0;
        nm_ttm = ttm;
    }
    nm_eval = best;
    nm_depth = depth;
    nm_ply = ply;
    tt_store();
    return best;
}
#endif

/* The hash table's move for this position, if it is legal. */
COLD u8 hash_move(Move *m) {
    u8 k = (u8)key;
    Hash *t = TT_HIT(tt0, k) ? &tt0 : &tt1;
    return TT_HIT((*t), k) && legal_move(t->from[k] & (u8)~LOCK_SQ, t->to[k] & (u8)~LOCK_SQ, m);
}

COLD void new_game(void) {
    memset(&tt0, 0, sizeof tt0);
    memset(&tt1, 0, sizeof tt1);
    tt_age = 0;
#ifdef __mos__
    memset(mat_known, 0, sizeof mat_known); /* no entry: a side has at least one man */
#endif
    memset(hist, 0, sizeof hist);
}

COLD void engine_init(void) {
#ifdef __mos__
    page0[0] = 0;
    page8[0] = 8;
#endif
    mtop = mv;
    new_game();
    set_fen(start_fen);
}

/* ---- the clock ----
 * In frames (1/60 s). clock_start sets what one move may use; the front end's time_up(0) stops a
 * search at tm_hard, and time_up(1), after each finished iteration, asks clock_stop whether to
 * leave it at that: the next one, several times as long, is only started early in the move's
 * share. (Predicting its time from the last one's was no better.) */
u16 tm_target BIGRAM, tm_hard BIGRAM; /* tm_target 0: no clock */
static u8 tm_changed BIGRAM, tm_fell BIGRAM;

NOREC void clock_start(u16 left, u8 moves, u16 over) {
    /* every move left will lose about as much time as this one to reading the position and drawing */
    u32 spare = (u32)moves * (over + CLOCK_SPARE);
    u16 per, keep;
    left = left > spare ? left - (u16)spare : 1;
    per = left / moves;
    keep = (u16)(moves - 1) * (per >> 2); /* always leave the other moves a quarter of their share */
    if (moves > t_Horizon) moves = t_Horizon; /* most games are over sooner: spend a little more early */
    tm_target = left / moves;
    u32 h = (u32)tm_target * t_Hard / 100;
    left -= keep;
    tm_hard = (h > left ? left : (u16)h) + over;
    tm_target += over; /* time_up counts it as used */
}

NOREC u8 clock_stop(u16 used) {
    u16 pct = t_Allow;
    if (tm_changed) pct += t_Chg;
    if (tm_fell) pct += t_Fell;
    return used >= (u32)tm_target * pct / 100;
}

Move search(u8 max_depth) {
    Move best = {0, 0, 0};
    u8 legal = 0;
    nodes = 0;
    search_stop = 0;
    search_depth = 0;
    search_score = 0;
    mtop = mv;
    memset(killers, 0, sizeof killers);
    for (u16 i = 0; i < sizeof hist; i++) hist[i] >>= 1;
    /* a legal move to fall back on */
    gen(GEN_ALL);
    cur_in_check = 1;
    for (Move *q = mv; q < mtop; q++)
        if (make_move(*q)) {
            unmake_move();
            if (!legal++) best = *q;
            else break;
        }
    mtop = mv;
    if (!legal || (legal == 1 && tm_target)) return best; /* on the clock, a forced move needs no search */
    tt_age ^= TT_AGE;
    for (u8 d = 1; d <= max_depth && d < MAX_PLY - 2; d++) {
        root_best = best;
        s16 sc; /* aspiration: a narrow window around the last score, then open on the side it left */
        if (d > 2 && search_score < 5000 && search_score > -5000) {
            s16 lo = search_score - t_Asp, hi = search_score + t_Asp;
            sc = negamax(lo, hi, d, 0, 0);
            if (!search_stop && (sc <= lo || sc >= hi)) sc = negamax(sc <= lo ? -INF : lo, sc <= lo ? hi : INF, d, 0, 0);
        } else
            sc = negamax(-INF, INF, d, 0, 0);
        /* root_best only changes after a fully searched move beats the others, so it is
         * usable even if the iteration was cut short */
        tm_changed = d > 1 && !same(best, root_best);
        best = root_best;
        if (search_stop) break;
        tm_fell = d > 1 && sc < search_score - 25;
        search_score = sc;
        search_depth = d;
        if (sc > MATE - 100 || sc < -MATE + 100) break;
        if (time_up(1)) break;
    }
    return best;
}

#ifdef ENGINE_NES
/* A guess at the other side's move, made as a game move but so that it can be taken back after a
 * search from there: that writes over its undo record. */
static u8 *const record[15] = {u_from, u_to, u_flag, u_cap, u_castle, u_ep, u_half, u_phase,
                               u_key0, u_key1, u_key2, u_mg0, u_mg1, u_eg0, u_eg1};
static u8 kept[15];
COLD u8 guess_make(Move m) {
    cur_in_check = 1;
    if (!make_move(m)) return 0;
    for (u8 i = 0; i < 15; i++) kept[i] = record[i][0];
    usp = 0;
    keep_totals();
    return 1;
}
COLD void guess_undo(void) {
    for (u8 i = 0; i < 15; i++) record[i][0] = kept[i];
    usp = 1;
    unmake_move();
}
#endif
