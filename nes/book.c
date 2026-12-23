/* The opening book: made and described by tools/nes_book.py. Included by nes_main.c, for which it is
 * in the CHR-ROM (bookdata.S), and by host_main.c, which has the same file compiled in. */
#define BOOK_BANKS 31 /* of 8 KB; also in bookdata.S; nes_book.py pack --banks 31 */
#define BOOK_SLOTS 51 /* moves in a page of 256 bytes, five bytes each */
#ifdef ENGINE_NES
/* Its code, and the display's, runs from a bank of its own, to keep the fixed ROM free. It calls
 * nothing that needs the engine's tables, which are in king_bank. */
#define BOOK_BANK 6
#define BOOK_MAP(n) (*(volatile u8 *)0x8000 = 6, *(volatile u8 *)0x8001 = (n))
#define BOOK_SECTION(x) __attribute__((section(".prg_rom_6." x)))
#define BOOK_CODE BOOK_SECTION("text") __attribute__((noinline))
extern u8 king_bank;
#else
#define BOOK_MAP(n) ((void)0)
#define BOOK_SECTION(x)
#define BOOK_CODE
static const u8 book_bin[] = {
#embed "book.bin"
};
_Static_assert(sizeof book_bin == BOOK_BANKS * 8192L, "BOOK_BANKS is the size of book.bin");
#endif
extern u8 rep_lo[], rep_hi[];
extern u16 hply;

/* The book's page k, read byte by byte. On the NES that is through the PPU, with the screen off: 1 KB
 * of the CHR-ROM at a time at its $1000. */
#ifdef ENGINE_NES
BOOK_CODE static void book_page(u16 k) {
    set_chr_bank(2, 8 + (u8)(k >> 2));
    vram_adr(0x1000 | (k & 3) << 8);
    (void)*(volatile u8 *)0x2007; /* the PPU answers one read late */
}
#define BOOK_BYTE() (*(volatile u8 *)0x2007)
#define BOOK_BEGIN() ppu_off()
#define BOOK_END() (set_chr_bank(2, 4), ppu_on_all())
#else
static const u8 *book_p;
#define book_page(k) (book_p = book_bin + 256L * (k))
#define BOOK_BYTE() (*book_p++)
#define BOOK_BEGIN() ((void)0)
#define BOOK_END() ((void)0)
#endif

static u32 book_h BIGRAM; /* CRC-32 of the board, four bits at a time: unlike `key` it has enough bits */
static const u32 crc4[16] BOOK_SECTION("rodata") = {
    0x00000000, 0x1db71064, 0x3b6e20c8, 0x26d930ac, 0x76dc4190, 0x6b6b51f4, 0x4db26158, 0x5005713c,
    0xedb88320, 0xf00f9344, 0xd6d6a3e8, 0xcb61b38c, 0x9b64c2b0, 0x86d3d2d4, 0xa00ae278, 0xbdbdf21c};
BOOK_CODE static void book_crc(u8 x) {
    book_h ^= x;
    book_h = book_h >> 4 ^ crc4[(u8)book_h & 15];
}

/* The position's hash, if it can be in the book. */
BOOK_CODE static u8 book_hash(void) {
    u8 e = 0, pawn = PAWN | side << 3, q = 0;
    if (pcount[0] + pcount[1] < 20) return 0;
    for (u16 r = 0; r < hply; r++)
        if (rep_lo[r] == (u8)key && rep_hi[r] == (u8)(key >> 8)) return 0; /* round in circles: think */
    book_h = 0xffffffff;
    do book_crc(board[q]); while ((q = (q + 9) & 0x77));
    if (ep != NOSQ) { /* counts only if a pawn can take */
        u8 b = side ? ep + 16 : ep - 16;
        if (board[(u8)(b - 1)] == pawn || board[(u8)(b + 1)] == pawn) e = 8 + (ep & 7);
    }
    book_crc(castle);
    book_crc(e);
    book_crc(side);
    return 1;
}

static u8 book_n BIGRAM, book_from[4] BIGRAM, book_to[4] BIGRAM; /* the moves found, with their weights in the top bits */
#define WEIGHT(from, to) ((from) >> 6 | ((to) >> 6) << 2)
static char book_text[6] BIGRAM;

/* Choose one. */
BOOK_CODE static void book_pick(u8 rnd) {
    u8 i, f, t, total = 0;
    for (i = 0; i < book_n; i++) total += WEIGHT(book_from[i], book_to[i]);
    while (rnd >= total) rnd -= total;
    for (i = 0; rnd >= (t = WEIGHT(book_from[i], book_to[i])); i++) rnd -= t;
    f = book_from[i], t = book_to[i];
    book_text[0] = 'a' + (f & 7);
    book_text[1] = '1' + (f >> 3 & 7);
    book_text[2] = 'a' + (t & 7);
    book_text[3] = t = '1' + (t >> 3 & 7);
    f = (f << 1 & 0x70) | (f & 7);
    book_text[4] = (t == '1' || t == '8') && TYPE(board[f]) == PAWN ? 'q' : 0;
    book_text[5] = 0;
}

/* The moves for the position's hash. */
BOOK_CODE static void book_find(void) {
    u16 k = (u16)((book_h >> 16) * (BOOK_BANKS * 32) >> 16);
    u8 c0 = (u8)book_h, c1 = (u8)(book_h >> 8), c2 = (u8)(book_h >> 16);
    for (;;) {
        book_page(k);
        for (u8 i = 0; i < BOOK_SLOTS; i++) {
            u8 x0 = BOOK_BYTE(), x1 = BOOK_BYTE(), x2 = BOOK_BYTE(), f = BOOK_BYTE(), t = BOOK_BYTE();
            if (!WEIGHT(f, t)) return; /* an empty slot: the page is not full */
            if (x0 == c0 && x1 == c1 && x2 == c2 && book_n < 4) {
                book_from[book_n] = f;
                book_to[book_n++] = t;
            }
        }
        if (++k == BOOK_BANKS * 32) k = 0;
    }
}

BOOK_CODE static u8 book_look(u8 rnd) {
    book_n = 0;
    if (!book_hash()) return 0;
    BOOK_BEGIN();
    book_find();
    BOOK_END();
    if (book_n) book_pick(rnd);
    return book_n;
}

/* A move from the book, if it has the position: rnd chooses between several. (Another position with
 * the same bits has a chance of about 1 in 130,000, and its move must also be legal here.) */
static u8 book_move(Move *m, u8 rnd) {
    u8 found;
    BOOK_MAP(BOOK_BANK);
    found = book_look(rnd);
    BOOK_MAP(king_bank); /* the engine's tables */
    return found && parse_move(book_text, m); /* only if it is legal */
}
