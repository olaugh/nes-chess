/* NES front end of the chess engine (MMC3, 8 KB PRG-RAM, 256 KB CHR-ROM).
 *
 * Human play: the D-pad moves the cursor, A picks up and drops a piece (a pawn
 * that promotes asks to what), B cancels, Select hands the side to move to the engine, Start opens the options: showing what
 * the engine thinks, letting it think on the person's time (pondering), both clocks, and a new game.
 * The engine plays 60 moves in 10 minutes, or as chosen, spending more where the choice is hard. The
 * person's clock counts the time used, or runs down like the engine's if a limit is chosen: then
 * either side can lose on time. They are beside the board, each at its side.
 *
 * Harness mode, for automated matches in an emulator (tools/nes_uci.py): the harness writes
 * a position ("startpos moves ..." or "fen ... moves ...") and a time in frames into
 * `mailbox` in PRG-RAM (or, with `moves` set, the frames left on its clock for that many moves)
 * there (its address comes from the ELF symbol table) and sets cmd to 1 (or
 * 3 to clear the hash and history first); the NES answers with the move, depth, score, nodes
 * and frames used, and sets cmd to 2. cmd is $80 while waiting. */
#include <mapper.h>
#include <neslib.h>
#include <string.h>
#include "engine.h"
#include "book.c"

MAPPER_PRG_ROM_KB(512);
MAPPER_PRG_RAM_KB(8);
MAPPER_CHR_ROM_KB(256); /* 8 of graphics, then the opening book */

/* the clocks against a person: 60 moves in the minutes chosen, then the same again */
#define CONTROL_MOVES 60

#define TEXT_MAX 616 /* a FEN and 100 moves: tools/nes_uci.py shortens longer games to that */
typedef struct {
    volatile u8 cmd;
    u8 depth;
    u16 movetime;
    u16 frames_used;
    s16 score;
    u32 nodes;
    char best[6];
    char text[TEXT_MAX];
    u8 moves; /* 0: movetime is for this move; else it is the clock, for so many moves */
    u8 book;
} Mailbox;
extern Mailbox mailbox; /* gen6502.s: all from `text` on is also the move stack */
extern Move mv[], *mtop; /* that stack, and its next free entry */
_Static_assert(sizeof(Mailbox) <= 18 + 640, "see set_position");

/* ---- time: neslib's NMI counts frames in FRAME_CNT1 (8 bits); widen it ---- */
extern volatile char FRAME_CNT1;
static u16 frames, started;
static u32 clk_left BIGRAM; /* the engine's clock against a person */
static u8 clk_moves BIGRAM;
static u8 last_fc;
static void tick(void) {
    u8 fc = FRAME_CNT1;
    frames += (u8)(fc - last_fc);
    last_fc = fc;
}
__attribute__((noinline)) static void next_frame(void) {
    ppu_wait_nmi();
    tick();
}

/* ---- playing a person ----
 * During a search the screen and the controller are looked after from time_up, every few frames: ui_tick,
 * which like all of the display runs from ROM bank 6 (see book.c). The engine's tables are not mapped
 * then, and in a search `board` is some position of the tree: ui_tick calls no engine code, and has the
 * position on the screen in `shown`. Nor does it wait for the picture: it puts what has changed (ui_dirty,
 * sq_new) in ui_buf, a little at a time, for the NMI handler (nmi.S) to write. */
static u8 ui_on;   /* 0 with the harness */
static u8 ui_mode; /* whose time it is, and what the engine does in it */
enum { IDLE, PONDER, THINK };
static u8 act; /* what the person wants: ends the search, and the turn */
enum { NOTHING, MOVE, SWAP, OPTIONS, HARNESS, FLAG };
static u8 act_from, act_to; /* MOVE */
static u8 choosing; /* what the person's pawn becomes, while that is being chosen; else 0 */
static u8 opt_show, opt_ponder;
static u8 opt_you, opt_nes; /* the clocks: which of minutes[] for 60 moves; 0: no limit, for the person only */
static u8 human_side, harness, menu_on;
static u8 over; /* the game is; 2: on time */

volatile u8 pad_on, pad_held, pad_new; /* nmi.S */
extern volatile char VRAM_UPDATE;      /* neslib: 1 for the next NMI to update sprites and picture */
#define UI_MAX 72                      /* bytes for one NMI, or it is not done before the picture starts */
volatile u8 ui_buf[UI_MAX + 2];        /* empty if it starts with a 0 */
void ui_flush(void);                   /* nmi.S */

static u8 ui_dirty; /* to be drawn: rows 22 to 27, then the clocks beside Black's and White's side */
#define ROW(y) (1 << ((y) - 22))
enum { MOVES_AT = 22, MSG_AT = 24, BEST_AT = 26, NODES_AT = 27 }; /* the menu takes all six */
#define CLOCKS 0xC0
#define CLOCK_OF(side) ((side) ? 0x40 : 0x80)
static u8 shown[64];         /* pieces, a1 = 0, h8 = 63 */
static u8 sq_new[12], sq_n;  /* squares to be drawn: at most 4 for a move */
static char last[2][8];      /* the last moves; White's is empty if not known */
static u16 move_no;          /* 0: no move yet */
static char best_san[8], guess_san[8];
static Move best_shown;      /* what best_san is */
static Move guess;           /* the person's next move, if from is not NOSQ */
static Move reply;           /* the same after root_best: what the search expects then */
static u8 forced;            /* there is only one answer to the guess */
static u8 booked BIGRAM;     /* the last move came from the opening book */
static u8 book_misses;       /* in a row */
static const char *msg;      /* in row MSG_AT */

static u8 sec_at;    /* (u8)frames when the running clock's second began */
static u16 eng_sec;  /* on the screen: the seconds the engine has left, rounded up, */
static u16 you_sec;  /* and those the person has used */
static u16 you_limit; /* the seconds granted to the person so far, 0: no limit */
static u8 you_moves;  /* to be made in them */
static u8 you_part;  /* the frames beyond them, while that clock stands */
static u16 charge;   /* frames when the engine's clock was started */
static u16 ponder_from; /* frames when the search on the guess began, */
static u8 ponder_sec;   /* and how long it has pondered: seconds, 255 at most */

#define KEEP BOOK_SECTION("rodata")
#define TEXT(name, s) static const char name[] = s /* in the fixed bank, which has the room */
TEXT(T_YOURS, "YOUR MOVE");
TEXT(T_BOOK, "FROM THE BOOK. YOUR MOVE");
TEXT(T_THINK, "THINKING...");
TEXT(T_MATE, "CHECKMATE   START: NEW GAME");
TEXT(T_STALE, "STALEMATE   START: NEW GAME");
TEXT(T_LOST, "YOUR TIME IS UP: NES WINS");
TEXT(T_WON, "NES OUT OF TIME: YOU WIN");
TEXT(T_DRAW, "TIME IS UP: DRAW");
static const u8 minutes[] KEEP = {0, 1, 2, 3, 5, 10, 15, 30, 60};
#define CLOCK_OPTIONS (sizeof minutes)
#define TEN_MINUTES 5

#define IN_BANK(call) (BOOK_MAP(BOOK_BANK), call, BOOK_MAP(king_bank))

/* ---- building an update ---- */
static u8 up, up_end, up_first, direct; /* direct: the picture is off, write at once */

BOOK_CODE static void out(u8 c) { ui_buf[up++] = c; }
BOOK_CODE static void outs(const char *s) {
    while (*s) out(*s++);
}
/* Begin a run of n tiles. Until the end ui_buf starts with a 0, so an NMI leaves it alone. */
BOOK_CODE static void run_at(u16 adr, u8 n) {
    if (up) out(adr >> 8);
    else {
        up_first = adr >> 8;
        out(0);
    }
    out((u8)adr);
    out(n);
    up_end = up + n;
}
BOOK_CODE static void fill(void) {
    while (up < up_end) out(' ');
}
BOOK_CODE static void send(void) {
    out(0);
    ui_buf[0] = up_first;
    up = 0;
    if (direct) ui_flush();
    else VRAM_UPDATE = 1;
}

/* A number, right-aligned in at least so many places. */
BOOK_CODE static void number(u32 v, u8 width) {
    static const u32 ten[7] KEEP = {1000000, 100000, 10000, 1000, 100, 10, 1};
    u8 any = 0;
    for (u8 i = 0; i < 7; i++) {
        u8 d = '0';
        while (v >= ten[i] && d < '9') v -= ten[i], d++;
        if (d != '0' || i == 6) any = 1;
        if (any) out(d);
        else if ((u8)(7 - i) <= width) out(' ');
    }
}

/* ---- the picture ---- */
static const char palette[32] = {
    0x0F, 0x37, 0x30, 0x0F, /* light square, white piece (text uses this one) */
    0x0F, 0x37, 0x0F, 0x30, /* light square, black piece */
    0x0F, 0x17, 0x30, 0x0F, /* dark square, white piece */
    0x0F, 0x17, 0x0F, 0x30, /* dark square, black piece */
    0x0F, 0x2A, 0x16, 0x0F, /* sprites: cursor green, white with a piece picked up; outlined in black */
    0x0F, 0x30, 0x2A, 0x0F, 0x0F, 0x30, 0x30, 0x30, 0x0F, 0x30, 0x30, 0x30,
};
#define BX 8 /* board's top-left tile */
#define BY 4

/* the palette of a square, for the attribute table */
BOOK_CODE static u8 tint(u8 s) { return ((s >> 3 ^ s) & 1 ? 0 : 2) | shown[s] >> 3; }

/* A square of `shown`: its four tiles, and the byte with the palettes of the four squares about it. 14 bytes. */
BOOK_CODE static void draw_square(u8 s) {
    u8 p = shown[s], f = s & 7, row = 7 - (s >> 3), tile = p ? 0x80 + 4 * TYPE(p) : 0x80, one = p ? 1 : 0;
    u16 adr = NTADR_A(BX, BY) + (row << 6) + 2 * f;
    run_at(adr, 2);
    out(tile);
    out(tile += one);
    run_at(adr + 32, 2);
    out(tile += one);
    out(tile + one);
    s = (s & 0x36) + 8; /* the top left one */
    run_at(0x23C0 + (BY / 4) * 8 + BX / 4 + (row >> 1) * 8 + (f >> 1), 1);
    out(tint(s) | tint(s + 1) << 2 | tint(s - 8) << 4 | tint(s - 7) << 6);
}

BOOK_CODE static void clock_text(u16 sec) {
    u16 min = 0;
    while (sec >= 60) sec -= 60, min++;
    number(min, 3);
    out(':');
    out('0' + (u8)sec / 10);
    out('0' + (u8)sec % 10);
}

/* The clock beside a side of the board: whose, the time, and the moves the engine has to make in it. */
BOOK_CODE static void draw_clock(u8 side) {
    u16 adr = side ? NTADR_A(25, BY + 1) : NTADR_A(25, BY + 12);
    u8 eng = side != human_side;
    run_at(adr, 6);
    outs(eng ? "   NES" : "   YOU");
    run_at(adr + 32, 6);
    clock_text(eng ? eng_sec : you_limit ? you_limit - you_sec : you_sec);
    run_at(adr + 64, 6);
    if (eng || you_limit) {
        number(eng ? clk_moves : you_moves, 2);
        outs(" MVS");
    }
    fill();
}

/* The score, from the engine's side: in pawns, or the moves to mate. */
BOOK_CODE static void score_text(void) {
    s16 v = search_score;
    if (v < 0) {
        v = -v;
        out('-');
    } else if (v <= MATE - 100)
        out('+');
    if (v > MATE - 100) {
        out('M');
        number((MATE + 1 - v) >> 1, 1);
        return;
    }
    u8 pawns = 0;
    while (v >= 100) v -= 100, pawns++;
    number(pawns, 1);
    out('.');
    out('0' + (u8)v / 10);
    out('0' + (u8)v % 10);
}

static u8 menu_at, menu_sure;
enum { M_SHOW, M_PONDER, M_YOU, M_NES, M_NEW, M_BACK, M_ITEMS };
BOOK_CODE static void draw_menu(u8 i) {
    out(i == menu_at ? '>' : ' ');
    out(' ');
    if (i <= M_PONDER) {
        outs(i == M_SHOW ? "SHOW THINKING       " : "PONDER ON YOUR TIME ");
        outs((i == M_SHOW ? opt_show : opt_ponder) ? "ON" : "OFF");
    } else if (i <= M_NES) {
        u8 m = minutes[i == M_YOU ? opt_you : opt_nes];
        outs(i == M_YOU ? "YOUR CLOCK  " : "NES CLOCK   ");
        if (m) {
            number(m, 2);
            outs(" MIN/60 MVS");
        } else
            outs("NO LIMIT");
    } else if (i == M_NEW)
        outs(menu_sure ? "NEW GAME: SURE?  A: YES" : "NEW GAME");
    else
        outs("BACK TO THE GAME");
}

/* A row of text below the board. 31 bytes. */
#define ROW_X 2
#define ROW_WIDTH 28
BOOK_CODE static void draw_row(u8 y) {
    run_at(NTADR_A(ROW_X, 0) + ((u16)y << 5), ROW_WIDTH);
    if (menu_on)
        draw_menu(y - 22);
    else if (y == MOVES_AT) {
        if (harness) {
            if (!last[0][0]) goto end;
            outs("LAST ");
            outs(last[0]);
            outs("  DEPTH ");
            number(search_depth, 1);
        } else if (!move_no)
            outs("YOUR MOVE: D-PAD AND A");
        else {
            number(move_no, 1);
            outs(last[0][0] ? ". " : "... ");
            outs(last[0]);
            if (last[0][0]) out(' ');
            outs(last[1]);
        }
    } else if (y == MSG_AT) {
        if (harness) {
            if (!last[0][0]) goto end;
            if (booked) {
                outs("FROM THE BOOK");
                goto end;
            }
            outs("NODES ");
            number(nodes, 1);
            outs(" SCORE ");
            score_text();
        } else if (choosing) {
            outs("PROMOTE TO ");
            outs(choosing == QUEEN ? "QUEEN" : choosing == ROOK ? "ROOK" : choosing == BISHOP ? "BISHOP" : "KNIGHT");
        } else if (msg)
            outs(msg);
        else if (!move_no)
            outs("SELECT: THE NES MOVES");
    } else if (choosing) {
        if (y == BEST_AT) outs("LEFT/RIGHT  A: OK  B: BACK");
    } else if (!harness && (!move_no || over == 2)) {
        if (y == BEST_AT) outs(over ? "START: NEW GAME" : "START: OPTIONS");
    } else if (opt_show && !harness) {
        if (y == BEST_AT && search_depth) {
            outs("DEPTH ");
            number(search_depth, 1);
            outs("  ");
            score_text();
            outs("  ");
            outs(best_san);
        } else if (y == NODES_AT) {
            if (search_depth) {
                outs("NODES ");
                number(nodes, 1);
            }
            if (ui_mode == PONDER) {
                while (up < (u8)(up_end - 14)) out(' ');
                outs("PONDER ");
                outs(guess_san);
            }
        }
    }
end:
    fill();
}

/* Put the next of what has to be drawn in ui_buf, if that is free. */
BOOK_CODE static void ui_draw(void) {
    if (ui_buf[0]) return;
    up = 0;
    while (sq_n && up <= UI_MAX - 14) draw_square(sq_new[--sq_n]);
    if (!up)
        for (u8 i = 0, b = 1; i < 8; i++, b <<= 1)
            if (ui_dirty & b && up <= UI_MAX - 31) {
                ui_dirty &= ~b;
                if (i < 6) draw_row(22 + i);
                else draw_clock(i == 6);
            }
    if (up) send();
}

/* All of it, with the picture off. */
BOOK_CODE static void draw(void) {
    ppu_off();
    vram_adr(NTADR_A(0, 0));
    vram_fill(' ', 32 * 30);
    up = sq_n = 0;
    direct = 1;
    for (u8 i = 0, s = 0; i < 64; i++, s = (s + 9) & 0x77) shown[i] = board[s];
    for (u8 r = 0; r < 8; r++) {
        u8 s = 56 - 8 * r;
        run_at(NTADR_A(BX - 2, BY) + ((u16)r << 6), 18);
        out('8' - r);
        out(' ');
        for (u8 i = 0; i < 8; i++) {
            u8 p = shown[s + i], t = p ? 0x80 + 4 * TYPE(p) : 0x80;
            out(t);
            out(p ? t + 1 : t);
        }
        send();
        run_at(NTADR_A(BX, BY + 1) + ((u16)r << 6), 16);
        for (u8 i = 0; i < 8; i++) {
            u8 p = shown[s + i], t = p ? 0x82 + 4 * TYPE(p) : 0x80;
            out(t);
            out(p ? t + 1 : t);
        }
        send();
    }
    run_at(NTADR_A(BX, BY + 16), 15);
    for (u8 f = 0; f < 8; f++) {
        out('a' + f);
        if (f < 7) out(' ');
    }
    send();
    run_at(NTADR_A(11, 1), 9);
    outs("NES CHESS");
    send();
    run_at(NTADR_A(3, 28), 27);
    outs("GITHUB.COM/OLAUGH/NES-CHESS");
    send();
    vram_adr(0x23C0);
    vram_fill(0, 64);
    for (u8 r = 0; r < 4; r++) {
        run_at(0x23C0 + 8 + 2 + 8 * r, 4);
        for (u8 s = 56 - 16 * r, i = 0; i < 4; i++, s += 2)
            out(tint(s) | tint(s + 1) << 2 | tint(s - 8) << 4 | tint(s - 7) << 6);
        send();
    }
    ui_dirty = harness ? ROW(MOVES_AT) | ROW(MSG_AT) : 0xFF;
    while (ui_dirty) ui_draw();
    direct = 0;
    ppu_on_all();
}

BOOK_CODE static void show_square(u8 s, u8 p) {
    s = SQ64(s);
    shown[s] = p;
    sq_new[sq_n++] = s;
}

BOOK_CODE static void grant_time(void) {
    u16 more = minutes[opt_you] * 60;
    you_moves = CONTROL_MOVES;
    if (you_limit <= 65535u - more) you_limit += more;
}

/* A move and its name on the screen. */
BOOK_CODE static void show_move(const Move *m, const char *name) {
    u8 f = m->from, t = m->to, p = shown[SQ64(f)], black = COLOR(p);
    show_square(f, 0);
    show_square(t, m->flag & 7 ? (p & 8) | (m->flag & 7) : p);
    if (m->flag & F_EP) show_square((f & 0x70) | (t & 7), 0);
    if (m->flag & F_CASTLE) {
        show_square(t > f ? f + 3 : f - 4, 0);
        show_square(t > f ? f + 1 : f - 1, (p & 8) | ROOK);
    }
    if (!black) {
        move_no++;
        last[1][0] = 0;
    } else if (!move_no)
        move_no = 1;
    memcpy(last[black], name, 8);
    if (you_limit && (black ? 1 : 0) == human_side && !--you_moves) grant_time();
    ui_dirty |= ROW(MOVES_AT) | (move_no == 1 ? ROW(BEST_AT) : 0);
}

/* ---- cursor sprites ---- */
static u8 cur_f, cur_r, sel; /* sel: the square of the piece picked up, or NOSQ */
BOOK_CODE static void draw_cursor(void) {
    u8 x = (BX + 2 * cur_f) * 8, y = (BY + 2 * (7 - cur_r)) * 8 - 1;
    u8 a = sel == NOSQ ? 0 : 1;
    VRAM_UPDATE = 0; /* no NMI in the middle */
    oam_clear();
    oam_spr(x, y, 0xF0, a);
    oam_spr(x + 8, y, 0xF0, a | 0x40);
    oam_spr(x, y + 8, 0xF0, a | 0x80);
    oam_spr(x + 8, y + 8, 0xF0, a | 0xC0);
    VRAM_UPDATE = 1;
}

/* ---- the clocks ---- */
/* They tick once a second of the side to move's time (ui_tick); these start one. */
BOOK_CODE static void your_clock(void) { sec_at = (u8)frames - you_part; }
BOOK_CODE static void stop_your_clock(void) { you_part = (u8)frames - sec_at; }
BOOK_CODE static void show_left(void) { eng_sec = (u16)((clk_left + 59) / 60); }
BOOK_CODE static void grant_nes(void) {
    clk_moves = CONTROL_MOVES;
    clk_left += minutes[opt_nes] * 3600ul;
}
BOOK_CODE static void engine_clock(void) {
    show_left();
    sec_at = (u8)frames - (u8)(eng_sec * 60ul - clk_left);
    charge = frames;
    ui_dirty |= CLOCKS;
}

/* The chosen clocks afresh. */
BOOK_CODE static void reset_you(void) {
    you_sec = you_limit = 0;
    you_part = 0;
    grant_time();
}
BOOK_CODE static void reset_nes(void) {
    clk_left = 0;
    grant_nes();
    engine_clock();
}

/* The limits for this move. clock_start counts in 16 bits, as time_up does: of a longer time it gets a
 * part, for as many fewer moves (of those over which it would spread the time). */
__attribute__((noinline)) static void set_limits(u16 used) {
    u32 left = clk_left;
    u8 moves = clk_moves;
    if (left > 60000 && moves > 45) moves = 45; /* t_Horizon */
    while (left > 60000) {
        left >>= 1;
        moves = (moves + 1) >> 1;
    }
    clock_start((u16)left, moves, used);
}

/* The person played the guess: the search under way goes on, now as the engine's own. Its limits
 * count the time pondered, its clock does not. If no iteration would be started after so long, the one
 * under way is not worth the engine's own time either: it might take all of the hard limit. */
BOOK_CODE static void guessed(void) {
    u16 before = ponder_sec == 255 ? 255 * 60 : frames - ponder_from;
    stop_your_clock();
    ui_mode = THINK;
    show_move(&guess, guess_san);
    engine_clock();
    set_limits(0);
    if (forced || clock_stop(before)) tm_hard = 0;
    time_mask = TIME_MASK;
    started = frames - before;
    msg = T_THINK;
    ui_dirty |= ROW(MSG_AT) | ROW(NODES_AT);
}

/* The buttons pressed since the last time. */
BOOK_CODE static u8 pressed(void) {
    u8 t;
    pad_on = 0;
    t = pad_new;
    pad_new = 0;
    pad_on = 1;
    return t;
}

/* Clocks, controller, display; nonzero to stop the search. */
BOOK_CODE static u8 ui_tick(void) {
    if (over) sec_at = (u8)frames;
    while ((u8)((u8)frames - sec_at) >= 60) {
        sec_at += 60;
        if (ui_mode == THINK) {
            if (eng_sec) eng_sec--;
            ui_dirty |= CLOCK_OF(human_side ^ 1);
        } else {
            if (you_sec < (you_limit ? you_limit : 59999)) you_sec++; /* 999:59, all there is room for */
            ui_dirty |= CLOCK_OF(human_side);
            if (ponder_sec != 255) ponder_sec++;
            if (you_limit && you_sec >= you_limit && !over) act = FLAG;
        }
        if (ui_mode != IDLE && opt_show) ui_dirty |= ROW(NODES_AT);
    }
    u8 t = pressed();
    if (choosing) {
        if (!t || act)
            ;
        else if (t & PAD_A) act = MOVE;
        else if (t & PAD_B) act = SWAP; /* or not to move after all */
        else {
            if (t & PAD_RIGHT && --choosing < KNIGHT) choosing = QUEEN;
            if (t & PAD_LEFT && ++choosing > QUEEN) choosing = KNIGHT;
            ui_dirty |= ROW(MSG_AT);
        }
    } else if (t) {
        if (t & PAD_START && act != FLAG) act = OPTIONS;
        if (t & PAD_LEFT && cur_f > 0) cur_f--;
        if (t & PAD_RIGHT && cur_f < 7) cur_f++;
        if (t & PAD_UP && cur_r < 7) cur_r++;
        if (t & PAD_DOWN && cur_r > 0) cur_r--;
        if (ui_mode != THINK && !act) {
            u8 sq = cur_r * 16 + cur_f, p = shown[SQ64(sq)];
            if (t & PAD_B) sel = NOSQ;
            if (over)
                ;
            else if (t & PAD_SELECT)
                act = SWAP, sel = NOSQ;
            else if (t & PAD_A) {
                if (p && COLOR(p) == human_side)
                    sel = sq;
                else if (sel != NOSQ) {
                    if (ui_mode == PONDER && sel == guess.from && sq == guess.to && !(guess.flag & 7))
                        guessed();
                    else {
                        act = MOVE;
                        act_from = sel;
                        act_to = sq;
                    }
                    sel = NOSQ;
                }
            }
        }
        draw_cursor();
    }
    ui_draw();
    return act;
}

/* ---- options ---- */
BOOK_CODE static void menu_row(void) { ui_dirty |= ROW(22 + menu_at); }
/* 1 for a new game, which takes a second press of A unless there is no game to lose. */
BOOK_CODE static u8 menu(void) {
    u8 r = 0;
    menu_on = 1;
    menu_at = over ? M_NEW : 0;
    menu_sure = 0;
    ui_dirty |= 0x3F;
    for (;;) {
        ui_draw();
        next_frame();
        u8 t = pressed();
        if (t & (PAD_START | PAD_B)) break;
        if (t) menu_row();
        if (t & (PAD_UP | PAD_DOWN)) {
            if (t & PAD_UP) menu_at = menu_at ? menu_at - 1 : M_ITEMS - 1;
            else if (++menu_at == M_ITEMS) menu_at = 0;
            if (menu_sure) ui_dirty |= ROW(22 + M_NEW);
            menu_sure = 0;
            menu_row();
        } else if (menu_at < M_NEW) {
            if (!(t & (PAD_A | PAD_LEFT | PAD_RIGHT))) continue;
            if (menu_at == M_SHOW) opt_show ^= 1;
            else if (menu_at == M_PONDER) opt_ponder ^= 1;
            else {
                u8 *o = menu_at == M_YOU ? &opt_you : &opt_nes, least = menu_at == M_NES;
                if (t & PAD_LEFT) *o = *o > least ? *o - 1 : CLOCK_OPTIONS - 1;
                else if (++*o == CLOCK_OPTIONS) *o = least;
            }
        } else if (t & PAD_A) {
            if (menu_at == M_BACK) break;
            if (menu_sure || over || !move_no) {
                r = 1;
                break;
            }
            menu_sure = 1;
        }
    }
    menu_on = 0;
    ui_dirty |= 0x3F;
    return r;
}

/* ---- thinking ---- */
__attribute__((noinline)) static u8 ui(void) {
    u8 r;
    BOOK_MAP(BOOK_BANK);
    r = ui_tick();
    BOOK_MAP(king_bank);
    return r;
}

/* The search has found a better move, at the root (search6502.s): its name for the screen. */
__attribute__((used, noinline)) void root_changed(void) {
    if (!ui_on) return;
    if (opt_ponder) { /* now the hash table still has the position after it */
        cur_in_check = 1;
        make_move(root_best);
        if (!hash_move(&reply)) reply.from = NOSQ;
        unmake_move();
    }
    if (!opt_show) return;
    if (best_shown.from == root_best.from && best_shown.to == root_best.to && best_shown.flag == root_best.flag) return;
    best_shown = root_best;
    san(root_best, best_san);
    ui_dirty |= ROW(BEST_AT);
}

/* little room on the hardware stack: the screen can wait */
static inline u8 stack_short(void) {
    u8 s;
    __asm__ volatile("tsx" : "=x"(s));
    return s < 72;
}

u8 time_up(u8 soft) {
    tick();
    if (ui_on) {
        if (soft && opt_show) ui_dirty |= ROW(BEST_AT) | ROW(NODES_AT);
        if ((ui_dirty | sq_n | pad_new || (u8)((u8)frames - sec_at) >= 60) && !stack_short() && ui()) return 1;
        if (ui_mode == PONDER) return 0;
    }
    u16 used = frames - started;
    return soft && tm_target ? clock_stop(used) : used >= tm_hard;
}

/* Think for so many frames, or with moves set, as clock_start decides, with so many frames left
 * for that many moves. The time counts from `started`. */
static Move think(u16 time, u8 moves, u8 book) { /* (against a person `time` is not used: set_limits) */
    Move m;
    tick();
    if (book && book_move(&m, (u8)frames + book)) {
        booked = 1;
        nodes = 0;
        search_depth = 0;
        search_score = 0;
        tick();
        mailbox.frames_used = frames - started;
        return m;
    }
    booked = 0;
    if (moves) {
        if (ui_on) set_limits(frames - started);
        else clock_start(time, moves, frames - started);
    } else {
        tm_target = 0;
        tm_hard = time; /* the last iteration is usable even if cut short: use all the time */
    }
    m = search(MAX_PLY - 3);
    tick();
    mailbox.frames_used = frames - started;
    return m;
}

/* ---- the game ----
 * This too is in ROM bank 6; what it needs of the engine is done here, with the engine's bank. */
static Move now;       /* the move it is about */
static char *now_san;  /* where its name goes */
enum { NEW_GAME, GAME_MOVE, LEGAL, THINK_TIMED, GUESS, THINK_ON, UNDO };
__attribute__((noinline)) static u8 engine(u8 what) {
    u8 r = 0;
    BOOK_MAP(king_bank);
    if (what == NEW_GAME) engine_init();
    else if (what == GAME_MOVE) { /* nonzero if it ends the game: 1 stalemate, 2 mate */
        san(now, now_san);
        play_move(now);
        if (!legal_moves(1)) r = in_check() ? 2 : 1;
    } else if (what == LEGAL)
        r = legal_move(act_from, act_to, &now);
    else if (what == THINK_TIMED)
        now = think(0, clk_moves, book_misses < 3);
    else if (what == GUESS) { /* the person's likely move, made, unless it ends the game; the answers to it, 2 at most */
        if (legal_move(guess.from, guess.to, &guess) || hash_move(&guess)) {
            san(guess, guess_san);
            guess_make(guess);
            r = legal_moves(2);
            if (!r) guess_undo();
        }
    } else if (what == THINK_ON)
        now = search(MAX_PLY - 3);
    else
        guess_undo();
    BOOK_MAP(BOOK_BANK);
    return r;
}

/* until the screen is up to date */
BOOK_CODE static void ui_finish(void) {
    do {
        next_frame();
        ui_tick();
    } while (ui_dirty | sq_n | ui_buf[0]);
}

BOOK_CODE static void start_game(void) {
    engine(NEW_GAME);
    reset_you();
    move_no = over = booked = book_misses = search_depth = human_side = 0;
    last[0][0] = last[1][0] = 0;
    msg = 0;
    sel = guess.from = NOSQ;
    reset_nes();
    draw();
    draw_cursor();
}

BOOK_CODE static void options(void) {
    u8 you = opt_you, nes = opt_nes;
    if (menu()) start_game();
    else if (!over) { /* a clock that was changed starts afresh */
        if (you != opt_you) reset_you();
        if (nes != opt_nes) reset_nes();
        ui_dirty |= CLOCKS;
    }
    act = NOTHING;
}

/* Has side s too little for a mate, even with the other's help? (By the men left, as Lichess counts FIDE's
 * rule: a lone king; one knight if the other has at most queens; bishops that are all, with the other's, on
 * one colour if there are no pawns and knights.) */
BOOK_CODE static u8 cannot_mate(u8 s) {
    u8 knights = 0, others = 0, light_men = 0, colours = 0; /* others: the other side's men but queens */
    if (pcount[s] == 1) return 1;
    for (u8 k = 0; k < 2; k++)
        for (u8 i = 1; i < pcount[k]; i++) {
            u8 q = plist[k][i], t = TYPE(board[q]);
            if (k == s) {
                if (t == PAWN || t == ROOK || t == QUEEN) return 0;
                if (t == KNIGHT) knights++;
            } else {
                if (t != QUEEN) others++;
                if (t == PAWN || t == KNIGHT) light_men++;
            }
            if (t == BISHOP) colours |= (q >> 4 ^ q) & 1 ? 1 : 2;
        }
    if (knights) return pcount[s] == 2 && !others;
    return !light_men && colours != 3;
}

/* The time of the side to move is up: the other wins, if it could at all. */
BOOK_CODE static void time_lost(const char *text) {
    over = 2;
    msg = cannot_mate(side ^ 1) ? T_DRAW : text;
    ui_dirty |= 0xFF;
}

/* Make the move `now`, and see if that ends the game. */
BOOK_CODE static void game_move(char *name) {
    now_san = name;
    u8 end = engine(GAME_MOVE);
    guess.from = NOSQ;
    show_move(&now, name);
    if (end) {
        over = 1;
        msg = end == 2 ? T_MATE : T_STALE;
        ui_dirty |= ROW(MSG_AT);
    }
}

/* The engine's time is over: play `now`, or if that is because of the options, nothing yet. */
BOOK_CODE static void engine_done(void) {
    u16 used = frames - charge;
    ui_mode = IDLE;
    ui_dirty |= CLOCKS | ROW(MSG_AT) | ROW(BEST_AT) | ROW(NODES_AT);
    if (act) { /* it will start again, with all of its time */
        show_left();
        options();
        return;
    }
    u8 late = used > clk_left;
    clk_left = late ? 0 : clk_left - used;
    show_left();
    if (late) {
        time_lost(T_WON);
        return;
    }
    if (!--clk_moves) {
        grant_nes();
        show_left();
    }
    msg = booked ? T_BOOK : T_YOURS;
    game_move(best_san);
    guess = reply;
}

BOOK_CODE static void engine_turn(void) {
    ui_mode = THINK;
    msg = T_THINK;
    best_shown.from = reply.from = NOSQ;
    engine_clock();
    ui_dirty |= ROW(MSG_AT);
    ui_finish();
    started = charge;
    if (!act) {
        engine(THINK_TIMED);
        /* looking in the book turns the picture off for a moment: not for ever once out of it */
        if (booked) book_misses = 0;
        else if (book_misses < 3) book_misses++;
    }
    engine_done();
}

/* The person's pawn promotes: to what? MOVE when that is settled (in `now`). The clock runs. */
BOOK_CODE static u8 choose(void) {
    choosing = QUEEN;
    ui_dirty |= ROW(MSG_AT) | ROW(BEST_AT) | ROW(NODES_AT);
    your_clock();
    while (!act) {
        next_frame();
        ui_tick();
    }
    stop_your_clock();
    now.flag = (now.flag & ~7) | choosing;
    choosing = 0;
    ui_dirty |= ROW(MSG_AT) | ROW(BEST_AT) | ROW(NODES_AT);
    u8 a = act;
    act = NOTHING;
    return a;
}

/* Until the person has done something, with the engine pondering if it is to. */
BOOK_CODE static void person_turn(void) {
    static char name[8];
    u8 n = 0, a;
    your_clock();
    if (opt_ponder && move_no && !over && !booked && (n = engine(GUESS))) {
        forced = n == 1;
        ui_mode = PONDER;
        ponder_sec = 0;
        ponder_from = frames;
        ui_dirty |= ROW(NODES_AT);
        best_shown.from = reply.from = NOSQ;
        tm_target = 0;
        time_mask = 3; /* look at the controller more often */
        engine(THINK_ON);
        time_mask = TIME_MASK;
    }
    while (!act && ui_mode != THINK) {
        next_frame();
        if (mailbox.cmd == 1 || mailbox.cmd == 3) act = HARNESS;
        else ui_tick();
    }
    if (ui_mode == THINK) { /* the guess was right */
        engine_done();
        return;
    }
    stop_your_clock();
    if (n) {
        engine(UNDO);
        ui_dirty |= ROW(NODES_AT);
    }
    ui_mode = IDLE;
    a = act;
    act = NOTHING;
    if (a == MOVE) {
        if (engine(LEGAL)) {
            if (now.flag & 7) a = choose();
            if (a == MOVE) game_move(name);
        }
        draw_cursor();
    } else if (a == SWAP) {
        human_side ^= 1;
        ui_dirty |= CLOCKS;
    } else if (a == OPTIONS)
        options();
    if (a == FLAG) {
        sel = NOSQ;
        time_lost(T_LOST);
        draw_cursor();
    }
}

BOOK_CODE static void game_turn(void) {
    if (!over && side != human_side) engine_turn();
    else person_turn();
}

/* The C soft stack (pointer in __rc0/__rc1) starts at the top of internal RAM, $0800, just
 * above the globals; deep searches overflowed it. main moves it to the top of PRG-RAM, $8000,
 * where tools/nes_ramcheck.py makes sure of enough room, and then runs the program. */
__attribute__((noinline)) static void run(void);
int main(void) {
    __asm__ volatile("lda #0\n sta __rc0\n lda #0x80\n sta __rc1" ::: "a");
    run();
    return 0;
}

__attribute__((noinline)) static void run(void) {
    set_prg_8000(0); /* the engine's tables (tables.h) */
    /* MMC3 CHR banks are undefined at power-on: map the first 8 KB of the CHR-ROM straight through */
    set_chr_bank(0, 0);
    set_chr_bank(1, 2);
    set_chr_bank(2, 4);
    set_chr_bank(3, 5);
    set_chr_bank(4, 6);
    set_chr_bank(5, 7);
    mailbox.moves = mailbox.book = booked = 0; /* (cartridge RAM holds anything at power-on) */
    mailbox.cmd = 0x80;
    time_mask = TIME_MASK;
    opt_nes = TEN_MINUTES;
    cur_f = 4;
    cur_r = 1;
    pal_all(palette);
    bank_bg(0);
    bank_spr(0);
    IN_BANK(start_game());
    ui_on = pad_on = 1;
    for (;;) {
        next_frame();
        if (mailbox.cmd == 1 || mailbox.cmd == 3) { /* harness */
            started = frames;
            harness = 1; /* from now on only the harness moves pieces */
            ui_on = pad_on = 0;
            if (mailbox.cmd == 3) new_game();
            if (!set_position(mailbox.text)) {
                strcpy(mailbox.best, "0000");
                mailbox.cmd = 2;
                continue;
            }
            IN_BANK(draw());
            Move m = think(mailbox.movetime, mailbox.moves, mailbox.book);
            move_str(m, mailbox.best);
            mailbox.nodes = nodes;
            mailbox.depth = search_depth;
            mailbox.score = search_score;
            mailbox.moves = mailbox.book = 0; /* the search's moves were written over them */
            mailbox.cmd = 2;
            if (m.from || m.to) {
                mtop = mv + 160; /* as in set_position: san may generate moves, and the next text may be there already */
                san(m, last[0]);
                mtop = mv;
                play_move(m);
            }
            IN_BANK(draw());
            continue;
        }
        if (harness) continue;
        IN_BANK(game_turn());
    }
}
