/* Host (and mos-sim) driver for the NES engine: UCI for match.py, perft, bench.
 *   nesengine                 UCI
 *   nesengine perft D [FEN]
 *   nesengine bench [depth]   fixed-depth searches of a few positions; on mos-sim it also
 *                             prints 6502 cycles (the sim's clock() counts them)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "engine.h"

#ifdef __mos__
#include <stdlib.h> /* sim: clock() = cycles */
#else
#include <time.h>
#include <unistd.h>
#include "book.c"
static u8 own_book; /* UCI option OwnBook */
static long now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec * 1000L + ts.tv_nsec / 1000000;
}
#endif

static u32 node_limit;
#ifdef EVAL_STATS
extern u32 n_eval, n_full, n_pk, n_noisy, n_quiet, n_make, n_main, n_added;
#endif
#ifdef TUNE
#define P(name, def, lo, hi) extern s16 name;
#include "params.h"
#undef P
static const struct { const char *name; s16 *v; int def, lo, hi; } params[] = {
#define P(name, def, lo, hi) {#name, &name, def, lo, hi},
#include "params.h"
#undef P
};
/* Estimated 6502 cycles of the search so far (COST_* from the simulator, build/ev/cost.py), so
 * "go nodes N" in a TUNE build means N times 10,000 cycles: settings compete at equal time. */
#include "cost.h"
#define FRAME 29780.5 /* cycles */
/* Clock=1: "go nodes N" plays 60 moves in 60 times that time, on the engine's own clock. */
static s16 use_clock;
static int clk_left, clk_moves;
static double cost(void) {
    return COST_NODE * nodes + COST_FULL * n_full + COST_PK * n_pk + COST_NOISY * n_noisy + COST_QUIET * n_quiet +
           COST_MAKE * n_make + COST_MAIN * n_main + COST_ADDED * n_added;
}
#endif
#ifndef __mos__
static long deadline, soft_deadline;
#endif

u8 time_up(u8 soft) {
#ifdef TUNE
    if (tm_target) {
        u16 used = (u16)(cost() / FRAME);
        return soft ? clock_stop(used) : used >= tm_hard;
    }
    if (node_limit) return cost() >= 10000.0 * node_limit * (soft ? t_Soft / 100.0 : 1);
#endif
    (void)soft;
    if (node_limit && nodes >= node_limit) return 1;
#ifndef __mos__
    if (deadline && now_ms() >= (soft ? soft_deadline : deadline)) return 1;
#endif
    return 0;
}

static const char *const bench_pos[] = {
    "startpos",
    "fen r3k2r/p1ppqpb1/bn2pnp1/3PN3/1p2P3/2N2Q1p/PPPBBPPP/R3K2R w KQkq - 0 1",
    "fen r1bq1rk1/pp2bppp/2n1pn2/3p4/2PP4/2N1PN2/PP3PPP/R2QKB1R w KQ - 0 8",
    "fen 8/2p5/3p4/KP5r/1R3p1k/8/4P1P1/8 w - - 0 1",
    "fen 6k1/5ppp/8/8/8/8/5PPP/3R2K1 w - - 0 1",
};

static void bench(u8 depth) {
    u32 total = 0;
#ifdef __mos__
    unsigned long c0 = clock();
#endif
    for (u8 i = 0; i < sizeof bench_pos / sizeof bench_pos[0]; i++) {
        new_game();
        set_position(bench_pos[i]);
        node_limit = 0;
        Move m = search(depth);
        char b[6];
        move_str(m, b);
        printf("position %u: bestmove %s score %d nodes %lu\n", i + 1, b, search_score, (unsigned long)nodes);
        total += nodes;
    }
    printf("bench depth %u: %lu nodes\n", depth, (unsigned long)total);
#ifdef EVAL_STATS
    printf("evals %lu, full evals %lu = %lu per 100 nodes, structure %lu\n", (unsigned long)n_eval, (unsigned long)n_full, (unsigned long)(100 * n_full / total), (unsigned long)(100 * n_pk / total));
#endif
#ifdef __mos__
    unsigned long cyc = clock() - c0;
    printf("cycles %lu, %lu cycles/node\n", cyc, cyc / total);
#endif
}

#ifndef __mos__
static void uci(void) {
    static char line[16384];
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    srandom((unsigned)(ts.tv_nsec ^ ts.tv_sec ^ (long)getpid() << 12));
    while (fgets(line, sizeof line, stdin)) {
        if (!strncmp(line, "uci", 3) && (line[3] == '\n' || line[3] == '\r' || !line[3])) {
            printf("id name nesengine\nid author mmxchess project\n");
#ifdef TUNE
            for (unsigned i = 0; i < sizeof params / sizeof params[0]; i++)
                printf("option name %s type spin default %d min %d max %d\n", params[i].name + 2, params[i].def, params[i].lo, params[i].hi);
#endif
#ifdef TUNE
            printf("option name Clock type spin default 0 min 0 max 1\n");
#endif
            printf("option name OwnBook type check default false\nuciok\n");
        } else if (!strncmp(line, "isready", 7))
            printf("readyok\n");
        else if (!strncmp(line, "ucinewgame", 10)) {
            new_game();
#ifdef TUNE
            clk_moves = clk_left = 0;
#endif
        } else if (!strncmp(line, "position ", 9)) {
            if (!set_position(line + 9)) printf("info string bad position\n");
        } else if (!strncmp(line, "go", 2)) {
            u8 depth = MAX_PLY - 3;
            long movetime = 0, mytime = 0, inc = 0;
            node_limit = 0;
            char *t;
            if ((t = strstr(line, " nodes "))) node_limit = strtoul(t + 7, NULL, 10);
            if ((t = strstr(line, " depth "))) depth = (u8)atoi(t + 7);
            if ((t = strstr(line, " movetime "))) movetime = atol(t + 10);
            if ((t = strstr(line, side ? " btime " : " wtime "))) mytime = atol(t + 7);
            if ((t = strstr(line, side ? " binc " : " winc "))) inc = atol(t + 6);
            deadline = soft_deadline = 0;
            long start = now_ms();
            if (movetime) {
                deadline = start + movetime;
                soft_deadline = start + movetime / 2;
            } else if (mytime) {
                long alloc = mytime / 30 + inc;
                deadline = start + alloc * 2;
                soft_deadline = start + alloc / 2;
            }
#ifdef TUNE
            n_full = n_pk = n_noisy = n_quiet = n_make = n_main = n_added = 0;
#endif
#ifdef TUNE
            tm_target = 0;
            if (use_clock && node_limit) {
                if (!clk_moves) clk_moves = 60, clk_left += (int)(60 * 10000.0 * node_limit / FRAME);
                clock_start((u16)(clk_left > 0 ? clk_left : 1), (u8)clk_moves, 0);
            }
#endif
            Move m;
            if (own_book && book_move(&m, (u8)(random() >> 8)))
                nodes = search_depth = 0, search_score = 0;
            else
                m = search(depth);
#ifdef TUNE
            if (use_clock) {
                clk_left -= (int)(cost() / FRAME) + CLOCK_SPARE - 2;
                clk_moves--;
                if (clk_left < 0) printf("info string clock overrun %d\n", clk_left);
                if (getenv("CLK")) printf("info string used %d of target %u hard %u, left %d for %d\n", (int)(cost() / FRAME), tm_target, tm_hard, clk_left, clk_moves);
            }
#endif
            char b[6];
            move_str(m, b);
            printf("info depth %u score cp %d nodes %lu\nbestmove %s\n", search_depth, search_score,
                   (unsigned long)nodes, b);
        } else if (!strncmp(line, "setoption name OwnBook value ", 29)) {
            own_book = line[29] == 't' || line[29] == '1';
#ifdef TUNE
        } else if (!strncmp(line, "setoption name ", 15)) {
            char nm[32];
            int v;
            if (sscanf(line + 15, "%31s value %d", nm, &v) != 2) continue;
            if (!strcmp(nm, "Clock")) use_clock = (s16)v;
            for (unsigned i = 0; i < sizeof params / sizeof params[0]; i++)
                if (!strcmp(nm, params[i].name + 2)) *params[i].v = (s16)v;
#endif
        } else if (!strncmp(line, "fen", 3)) {
            char f[100];
            get_fen(f);
            printf("fen %s\n", f);
        } else if (!strncmp(line, "san", 3)) { /* the legal moves in both notations (no underpromotions) */
            printf("san");
            for (u8 f = 0; f < 128; f++)
                for (u8 t = 0; t < 128; t++) {
                    Move m;
                    char a[6], b[8];
                    if ((f | t) & 0x88 || !legal_move(f, t, &m)) continue;
                    move_str(m, a);
                    san(m, b);
                    printf(" %s %s", a, b);
                }
            printf("\n");
        } else if (!strncmp(line, "quit", 4))
            break;
        fflush(stdout);
    }
}
#endif

int main(int argc, char **argv) {
    engine_init();
#ifdef __mos__
    (void)argc;
    (void)argv;
#ifdef SIMPROF
    {
        set_position(bench_pos[1]);
        unsigned long c0 = clock();
        u32 n = perft(3);
        unsigned long c1 = clock();
        printf("perft 3: %lu leaves, %lu cycles per leaf (gen + make + legality + unmake)\n", (unsigned long)n,
               (c1 - c0) / n);
        s16 acc = 0;
        c0 = clock();
        for (u16 i = 0; i < 1000; i++) acc += evaluate();
        c1 = clock();
        printf("evaluate: %lu cycles (%d)\n", (c1 - c0) / 1000, acc);
        c0 = clock();
        for (u16 i = 0; i < 1000; i++) acc += in_check();
        c1 = clock();
        printf("in_check: %lu cycles\n", (c1 - c0) / 1000);
    }
    return 0;
#endif
#ifdef SIMTEST
    for (u8 i = 0; i < sizeof bench_pos / sizeof bench_pos[0]; i++) {
        set_position(bench_pos[i]);
        printf("eval %u: %d perft3 %lu\n", i + 1, evaluate(), (unsigned long)perft(3));
    }
    set_position("fen r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1");
    printf("promotions: perft3 %lu\n", (unsigned long)perft(3));
    set_position("fen rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8");
    printf("promotions 2: perft3 %lu\n", (unsigned long)perft(3));
    set_position("fen 4k3/8/8/2pP4/8/8/8/4K3 w - c6 0 1");
    printf("en passant: perft4 %lu\n", (unsigned long)perft(4));
#else
    bench(5);
#endif
    return 0;
#else
    if (argc >= 3 && !strcmp(argv[1], "perft")) {
        char fen[256] = "startpos";
        if (argc > 3) {
            strcpy(fen, "fen");
            for (int i = 3; i < argc; i++) {
                strcat(fen, " ");
                strcat(fen, argv[i]);
            }
        }
        if (!set_position(fen)) { printf("bad position\n"); return 1; }
        printf("perft %d: %lu\n", atoi(argv[2]), (unsigned long)perft((u8)atoi(argv[2])));
        return 0;
    }
#ifdef HOST_TEST
    if (argc >= 2 && !strcmp(argv[1], "pltest")) {
        extern u32 pl_errors, chk_errors;
        u32 pl_test(u8 depth);
        static const char *const pos[] = {
            "startpos", bench_pos[1], bench_pos[3],
            "fen r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1",
            "fen rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8",
            "fen 4k3/8/8/2pP4/8/8/8/4K3 w - c6 0 1", "fen r3k2r/8/8/8/8/8/8/R3K2R b KQkq - 0 1"};
        for (u8 i = 0; i < sizeof pos / sizeof pos[0]; i++) {
            set_position(pos[i]);
            u32 n = pl_test(3);
            printf("%s: %lu nodes, %lu errors\n", pos[i], (unsigned long)n, (unsigned long)pl_errors);
            extern u32 chk_errors;
            u32 chk_test(u8 depth);
            set_position(pos[i]);
            n = chk_test(4);
            printf("  gives_check vs full test: %lu nodes, %lu errors\n", (unsigned long)n, (unsigned long)chk_errors);
        }
        return pl_errors != 0 || chk_errors != 0;
    }
#endif
    if (argc >= 2 && !strcmp(argv[1], "evaltest")) {
        for (u8 i = 0; i < sizeof bench_pos / sizeof bench_pos[0]; i++) {
            set_position(bench_pos[i]);
            printf("eval %u: %d perft3 %lu\n", i + 1, evaluate(), (unsigned long)perft(3));
        }
        set_position("fen r3k2r/Pppp1ppp/1b3nbN/nP6/BBP1P3/q4N2/Pp1P2PP/R2Q1RK1 w kq - 0 1");
        printf("promotions: perft3 %lu\n", (unsigned long)perft(3));
        set_position("fen rnbq1k1r/pp1Pbppp/2p5/8/2B5/8/PPP1NnPP/RNBQK2R w KQ - 1 8");
        printf("promotions 2: perft3 %lu\n", (unsigned long)perft(3));
        set_position("fen 4k3/8/8/2pP4/8/8/8/4K3 w - c6 0 1");
        printf("en passant: perft4 %lu\n", (unsigned long)perft(4));
        return 0;
    }
    if (argc >= 2 && !strcmp(argv[1], "bench")) {
        bench(argc >= 3 ? (u8)atoi(argv[2]) : 6);
        return 0;
    }
    uci();
    return 0;
#endif
}
