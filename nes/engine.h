/* A chess engine for the NES (6502), also built on the host for testing. 8-bit squares and
 * counters throughout; the large arrays go in the cartridge's 8 KB PRG-RAM on the NES. */
#ifndef NES_ENGINE_H
#define NES_ENGINE_H

#include <stdint.h>

typedef uint8_t u8;
typedef int8_t s8;
typedef uint16_t u16;
typedef int16_t s16;
typedef uint32_t u32;

#ifdef ENGINE_NES
#define BIGRAM __attribute__((section(".prg_ram.engine")))
/* code that is not speed-critical (setup, parsing, display) lives in PRG-ROM bank 1, which the
 * NES front end maps at $A000 for good at startup: the fixed 16 KB is full */
#define COLD
#else
#define BIGRAM
#define COLD
#endif

enum { EMPTY = 0, PAWN = 1, KNIGHT, BISHOP, ROOK, QUEEN, KING };
#define BLACK_BIT 8
#define COLOR(p) ((p) >> 3)
#define TYPE(p) ((p) & 7)
#define NOSQ 0x80
#define OFFBOARD 0xFF /* board[] value of the squares off the board */
#define SQ64(s) (((s) + ((s) & 7)) >> 1)
#define MAX_PLY 24 /* the assembly's tables by ply take about 45 bytes for each */
#define MATE 30000

/* flag: promotion type (0, or KNIGHT..QUEEN) in bits 0-2, plus: */
#define F_DOUBLE 0x10
#define F_EP 0x20
#define F_CASTLE 0x40
typedef struct { u8 from, to, flag, sc; } Move; /* sc: move-ordering score, scratch */

extern u8 board[256], side, castle, ep, halfmove;
extern u8 plist[2][16], pcount[2];
extern u32 key;
extern u32 nodes;
extern s16 search_score;
extern u8 search_depth, search_stop;
extern u8 cur_in_check;                 /* set before make_move: 1 is always right */
extern Move root_best;                 /* the search's move so far */

void engine_init(void);
void new_game(void);
u8 set_fen(const char *fen);           /* 0 on a malformed FEN */
u8 set_position(const char *line);     /* "startpos [moves ...]" or "fen F [moves ...]" */
u8 parse_move(const char *s, Move *m); /* a legal move in UCI notation */
void move_str(Move m, char *out);      /* 5 chars + NUL */
u8 legal_moves(u8 most);               /* how many, up to that */
u8 legal_move(u8 from, u8 to, Move *m); /* promotes to a queen */
u8 hash_move(Move *m);                 /* the hash table's, if it has a legal one */
void san(Move m, char *out);           /* e4, Nbd7, exd8=Q+, O-O#: 7 chars + NUL; m is legal, not made yet */
u8 guess_make(Move m);                 /* cartridge: play_move, but guess_undo takes it back, */
void guess_undo(void);                 /* also after a search */
void get_fen(char *out);               /* host build only */
u8 make_move(Move m);                  /* 0 (position unchanged) if illegal */
u8 play_move(Move m);                  /* make_move as a game move (never unmade) */
void unmake_move(void);
u8 in_check(void);
u32 perft(u8 depth);
s16 evaluate(void);
/* frames set aside per move, besides the measured overhead (`over`), for what follows the search */
#define CLOCK_SPARE 24
extern u16 tm_target, tm_hard;           /* see clock_start; tm_target 0: no clock */
/* this move's limits, from frames left for so many moves, `over` of them used already */
void clock_start(u16 left, u8 moves, u16 over);
u8 clock_stop(u16 used);               /* after an iteration: stop here? */
Move search(u8 max_depth);             /* stops when time_up() says so */

/* Platform hook, called every 256 nodes: nonzero to stop the search now. Also asked before
 * each new iteration with soft = 1 (stop if a new iteration is unlikely to finish). */
u8 time_up(u8 soft);
#ifdef ENGINE_NES
extern u8 time_mask; /* called every time_mask + 1 nodes (a power of 2); set before a search */
#endif

#endif
