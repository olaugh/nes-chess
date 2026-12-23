; The static evaluation's terms: eval_pieces and eval_structure do what their C twins in engine.c
; (host build) do. Called by eval_window (qs6502.s), each in its own bank with its tables, which
; tools/nes_tables.py makes from the weights. Only the caller-saved __rc2..__rc19 are used.

; engine.c puts these in the zero page (ZP)
  .zeropage files
  .zeropage side
  .zeropage st_zp
  .zeropage phase
  .zeropage pcount
  .zeropage ev_ply
  .zeropage emg
  .zeropage eeg

; ---- eval_pieces6502: mobility, threats, bishop pair, rooks on open files ----
; Adds to SUM, in sixteenths, already blended: ev_page has a page of weights for each phase weight,
; low bytes, then high bytes. A piece's mobility count starts at its own row of the page. Goes on to
; eval_total. In bank 3.
LO    = __rc2      ; the page: low bytes
HI    = __rc4      ; high bytes
BISH  = __rc6      ; 2 - bishops so far
KEEPY = __rc7
JUMP  = __rc8
CORR  = __rc10     ; from eval_window, as in qs6502.s
SUM   = __rc12
CODE  = __rc14     ; each side's pieces: minors + 8 * rooks + 64 * queens
PAWNS = __rc16     ; (eval_total) each side's pawns, 7 at most
V     = emg

OFF   = 0xff
PLIES = 25         ; MAX_PLY + 1
MOB_N = 0          ; rows of the page
MOB_B = 9
MOB_B2 = 23        ; with the pair
MOB_R = 37         ; file with an own pawn, with only theirs, with none
MOB_RSEMI = 52
MOB_ROPEN = 67
TPAWN = 82
TMINOR = 86

; SUM += or -= entry Y
.macro ADDW black
.if \black
  sec
  lda mos8(SUM)
  sbc (mos8(LO)),y
  sta mos8(SUM)
  lda mos8(SUM+1)
  sbc (mos8(HI)),y
  sta mos8(SUM+1)
.else
  clc
  lda (mos8(LO)),y
  adc mos8(SUM)
  sta mos8(SUM)
  lda (mos8(HI)),y
  adc mos8(SUM+1)
  sta mos8(SUM+1)
.endif
.endm

; X stays on the piece's square: every square it sees is a constant distance away. The guard
; bytes below board stop the rays that leave it at the bottom.

.macro STEP d, down, hit
.if \down
  lda board - (\d),x
.else
  lda board + (\d),x
.endif
  bne \hit
.endm

; one ray, \d squares per step (downwards if \down); Y counts the squares, an enemy's included.
; \minor: attacked rooks and queens score. \pawn: on these squares an enemy pawn attacks the piece
; (2: but if one stands on the ray before's too, that has counted)
.macro RAY d, down, black, minor, pawn=0
  STEP \d * 1, \down, .Lhit1\@
  STEP \d * 2, \down, .Lhit2\@
  STEP \d * 3, \down, .Lhit3\@
  STEP \d * 4, \down, .Lhit4\@
  STEP \d * 5, \down, .Lhit5\@
  STEP \d * 6, \down, .Lhit6\@
  STEP \d * 7, \down, .Lhit7\@
  tya                     ; all seven empty
  clc
  adc #7
  tay
  bne .Lend\@
.Lhit7\@:
  iny
.Lhit6\@:
  iny
.Lhit5\@:
  iny
.Lhit4\@:
  iny
.Lhit3\@:
  iny
.Lhit2\@:
  iny
.if !\pawn
.Lhit1\@:
.endif
.Lpiece\@:
  cmp #8                  ; less: White's, giving minus; so does OFF
.if \black
  bcs .Lend\@
  iny
.if \minor
  cmp #4
  bcc .Lend\@
  cmp #6
  beq .Lend\@
  jsr threat1
.endif
.else
  bmi .Lend\@
  iny
.if \minor
  cmp #12
  bcc .Lend\@
  cmp #14
  beq .Lend\@
  jsr threat0
.endif
.endif
.if \pawn
  jmp .Lend\@
.Lhit1\@:
  cmp #9 - 8 * \black
  bne .Lpiece\@
  iny
.if \pawn == 2
.if \black
  lda board-15,x
.else
  lda board+15,x
.endif
  cmp #9 - 8 * \black
  beq .Lend\@
.endif
  sty mos8(KEEPY)
  ldy #TPAWN + 1
  ADDW \black
  ldy mos8(KEEPY)
.endif
.Lend\@:
.endm

.macro HOP at, n, black
  lda \at,x
  bne .Lpiece_\n\black
  iny
.Lnext_\n\black:
.endm

.macro HOPPED n, black       ; a piece there: A
.Lpiece_\n\black:
  cmp #8
.if \black
  bcs .Lnext_\n\black
  iny
  cmp #4
  bcc .Lnext_\n\black
  cmp #6
  beq .Lnext_\n\black
  jsr threat1
.else
  bmi .Lnext_\n\black
  iny
  cmp #12
  bcc .Lnext_\n\black
  cmp #14
  beq .Lnext_\n\black
  jsr threat0
.endif
  jmp .Lnext_\n\black
.endm

; attacked by an enemy pawn? The end of a piece's routine
.macro PTHREAT type, black
.if \black
  lda board-15,x
  cmp #1
  beq .Lpawned\@
  lda board-17,x
  cmp #1
.else
  lda board+15,x
  cmp #9
  beq .Lpawned\@
  lda board+17,x
  cmp #9
.endif
  beq .Lpawned\@
  rts
.Lpawned\@:
  ldy #TPAWN + \type - 2
  jmp pawned\black
.endm

.macro SLOT i, black         ; entry \i of the piece list
.Lslot_\i\black:
  ldx plist + 16 * \black + \i
  lda board,x
  cmp #1 + 8 * \black
  beq .Lskip\@
  jsr piece\black
.Lskip\@:
.endm

.macro SIDE black
  lda #2
  sta mos8(BISH)
  lda pcount + \black     ; from the last entry down
  asl
  tax
  lda slots\black-2,x
  sta mos8(JUMP)
  lda slots\black-1,x
  sta mos8(JUMP+1)
  jmp (JUMP)
.irp i, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1
  SLOT \i, \black
.endr
.Lslot_0\black:
.endm

.macro CODEADD n, black
  lda mos8(CODE+\black)
  clc
  adc #\n
  sta mos8(CODE+\black)
.endm

; the piece A (no pawn) on X
.macro PIECES black
threat\black:             ; attacked by a minor: A is a rook or a queen; carry clear
  sty mos8(KEEPY)
  adc #TMINOR - 4 - 8 * (1 - \black)
  tay
  ADDW \black
  ldy mos8(KEEPY)
  rts

pawned\black:
  ADDW \black
  rts

piece\black:
  cmp #4 + 8 * \black
  bne .Lnorook\black
  jmp .Lrook\black
.Lnorook\black:
  bcs .Lqueen\black
  inc mos8(CODE+\black)
  ldy #MOB_N
  cmp #3 + 8 * \black
  bne .Lknight\black
  jmp .Lbishop\black

.Lqueen\black:             ; no mobility: it costs more time than it is worth
  CODEADD 64, \black
  PTHREAT 5, \black

  HOPPED 1, \black
  HOPPED 2, \black
  HOPPED 3, \black
  HOPPED 4, \black
.Lknight\black:
  HOP board+33, 1, \black
  HOP board+31, 2, \black
  HOP board+18, 3, \black
  HOP board+14, 4, \black
  HOP board-33, 5, \black
  HOP board-31, 6, \black
  HOP board-18, 7, \black
  HOP board-14, 8, \black
  ADDW \black
  PTHREAT 2, \black
  HOPPED 5, \black
  HOPPED 6, \black
  HOPPED 7, \black
  HOPPED 8, \black

.Lrook\black:
  CODEADD 8, \black
  ldy #MOB_R
  lda sq_file,x
  and files + \black
  bne .Lfile\black
  ldy #MOB_ROPEN
  lda sq_file,x
  and files + 1 - \black
  beq .Lfile\black
  ldy #MOB_RSEMI
.Lfile\black:
  RAY 16, 0, \black, 0
  RAY 16, 1, \black, 0
  RAY 1, 0, \black, 0
  RAY 1, 1, \black, 0
  ADDW \black
  PTHREAT 4, \black

.Lbishop\black:
  ldy #MOB_B
  dec mos8(BISH)
  bne .Lsingle\black
  ldy #MOB_B2
.Lsingle\black:
  RAY 15, 1 - \black, \black, 1
  RAY 17, 1 - \black, \black, 1
  RAY 15, \black, \black, 1, 1
  RAY 17, \black, \black, 1, 2
  ADDW \black
  rts
.endm

; the board, here so that its guard bytes come right before it (engine.c fills them)
  .section .bss.board,"aw",@nobits
  .globl board_guard, board
board_guard: .fill 33
board:       .fill 256

  .section .prg_rom_3.eval,"ax",@progbits
slots0:
.irp i, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
  .2byte .Lslot_\i\()0
.endr
slots1:
.irp i, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
  .2byte .Lslot_\i\()1
.endr
  PIECES 0
  PIECES 1

  .globl eval_pieces6502
eval_pieces6502:
  lda #0
  sta mos8(LO)
  sta mos8(CODE)
  sta mos8(CODE+1)
  lda #128
  sta mos8(HI)
  ldx phase
  lda ev_weight,x
  clc
  adc #mos16hi(ev_page)
  sta mos8(LO+1)
  sta mos8(HI+1)
  SIDE 0
  SIDE 1
  jmp ev_total

; ---- eval_total: material, then the whole score: in A (low) and X, and the correction in corr ----
; In bank 5.
.macro PAWNCOUNT black
  ldx mos8(CODE+\black)
  lda mos8(pcount+\black)
  clc                     ; less one: the king
  sbc mat_count,x
  cmp #8
  bcc .Lfew\@
  lda #7
.Lfew\@:
  sta mos8(PAWNS+\black)
.endm

; CORR += or -= the side's pieces with these pawns; X = its code
.macro MATERIAL black
  lda mat_row,x
  tay
  ora mos8(PAWNS+\black)
  tax
  tya
  ora mos8(PAWNS+1-\black)
  tay
.if \black
  sec
  lda mos8(CORR)
  sbc mat_own_lo,x
  sta mos8(CORR)
  lda mos8(CORR+1)
  sbc mat_own_hi,x
  sta mos8(CORR+1)
  sec
  lda mos8(CORR)
  sbc mat_opp_lo,y
  sta mos8(CORR)
  lda mos8(CORR+1)
  sbc mat_opp_hi,y
  sta mos8(CORR+1)
.else
  clc
  lda mat_own_lo,x
  adc mat_opp_lo,y
  sta mos8(JUMP)
  lda mat_own_hi,x
  adc mat_opp_hi,y
  sta mos8(JUMP+1)
  clc
  lda mos8(CORR)
  adc mos8(JUMP)
  sta mos8(CORR)
  lda mos8(CORR+1)
  adc mos8(JUMP+1)
  sta mos8(CORR+1)
.endif
.endm

; What the material was worth for the last few kinds of it: nearly always there. A kind is both sides'
; pieces and how many men they have; mat_known, White's men, is 0 in an empty entry (new_game).
KINDS = 16
  .section .prg_ram.material,"aw",@nobits
  .globl mat_known
mat_known: .fill KINDS
mat_men1:  .fill KINDS
mat_code0: .fill KINDS
mat_code1: .fill KINDS
mat_lo:    .fill KINDS
mat_hi:    .fill KINDS

  .section .prg_rom_5.eval,"ax",@progbits
  .globl eval_total
eval_total:
  lda phase
  clc
  adc mos8(pcount)
  asl
  adc mos8(pcount+1)
  and #KINDS - 1
  tax
  lda mat_known,x
  cmp mos8(pcount)
  bne 1f
  lda mat_men1,x
  cmp mos8(pcount+1)
  bne 1f
  lda mat_code0,x
  cmp mos8(CODE)
  bne 1f
  lda mat_code1,x
  cmp mos8(CODE+1)
  bne 1f
  clc
  lda mat_lo,x
  adc mos8(CORR)
  sta mos8(CORR)
  lda mat_hi,x
  adc mos8(CORR+1)
  sta mos8(CORR+1)
  jmp et_sum
1:
  stx mos8(KEEPY)
  lda mos8(CORR)          ; for now
  sta mat_lo,x
  lda mos8(CORR+1)
  sta mat_hi,x
  PAWNCOUNT 0
  PAWNCOUNT 1
  MATERIAL 1
  ldx mos8(CODE)
  MATERIAL 0
  ; White's pieces against Black's: matm[32 * White's row + Black's], signed, in half points
  lda #0
  sta mos8(LO)
  sta mos8(LO+1)
  ldx mos8(CODE)
  lda mat_row,x           ; 8 * the row
  asl
  rol mos8(LO+1)
  asl
  rol mos8(LO+1)
  sta mos8(JUMP)
  lda mos8(LO+1)
  adc #mos16hi(matm)
  sta mos8(LO+1)
  ldx mos8(CODE+1)
  lda mat_row,x
  lsr
  lsr
  lsr
  ora mos8(JUMP)
  tay
  ldx #0
  lda (mos8(LO)),y
  asl
  bcc 1f
  dex
  clc
1:
  adc mos8(CORR)
  sta mos8(CORR)
  txa
  adc mos8(CORR+1)
  sta mos8(CORR+1)
  ldx mos8(KEEPY)
  lda mos8(pcount)
  sta mat_known,x
  lda mos8(pcount+1)
  sta mat_men1,x
  lda mos8(CODE)
  sta mat_code0,x
  lda mos8(CODE+1)
  sta mat_code1,x
  sec
  lda mos8(CORR)
  sbc mat_lo,x
  sta mat_lo,x
  lda mos8(CORR+1)
  sbc mat_hi,x
  sta mat_hi,x
et_sum:
  ldy ev_ply
  ldx mos8(SUM)           ; CORR += SUM / 16
  lda sh_down,x
  ldx mos8(SUM+1)
  clc
  ora sh_up,x
  adc mos8(CORR)
  sta mos8(SUM)
  sta corr+1,y
  lda sh_sign,x
  adc mos8(CORR+1)
  sta mos8(SUM+1)
  sta corr+PLIES+1,y
  clc
  lda mos8(V)
  adc mos8(SUM)
  sta mos8(SUM)
  lda mos8(V+1)
  adc mos8(SUM+1)
  tax
  ldy phase
  lda side
  bne 1f
  lda mos8(SUM)
  clc
  adc ev_tempo,y
  bcc 2f
  inx
2:
  jmp ev_done
1:
  stx mos8(SUM+1)
  sec
  lda ev_tempo,y
  sbc mos8(SUM)
  tay
  lda #0
  sbc mos8(SUM+1)
  tax
  tya
  jmp ev_done

; ---- eval_structure6502: pawn structure, passed pawns and king shelter (pawn_files, eval_pawns,
; eval_shelter and eval_passed in engine.c) ----
; X = the entry of pk_* to fill in. Works on a byte of pawns for each rank, a bit each file, with
; tables of what so many supported pawns etc. on a rank are worth, as middlegame - endgame (D) and
; endgame (EG). In bank 4.
WP    = __rc2      ; White's pawns on ranks 1..6
                   ; two zero bytes, for the ranks beyond either side's pawns
BP    = __rc10     ; Black's
D     = __rc16
EG    = __rc18
WALL  = files      ; ranks of White's pawns gone through, together
BALL  = files+1

MASK  = st_zp
STOP  = st_zp+1
TMP   = st_zp+2
TWINS = st_zp+3    ; each side's files with a second pawn; 0xff: a third one somewhere

; add (or subtract) term number X of a table
.macro ADDT table, at, black
.if \black
  sec
  lda mos8(D)
  sbc \table\()_dl + \at,x
  sta mos8(D)
  lda mos8(D+1)
  sbc \table\()_dh + \at,x
  sta mos8(D+1)
  sec
  lda mos8(EG)
  sbc \table\()_el + \at,x
  sta mos8(EG)
  lda mos8(EG+1)
  sbc \table\()_eh + \at,x
  sta mos8(EG+1)
.else
  clc
  lda mos8(D)
  adc \table\()_dl + \at,x
  sta mos8(D)
  lda mos8(D+1)
  adc \table\()_dh + \at,x
  sta mos8(D+1)
  clc
  lda mos8(EG)
  adc \table\()_el + \at,x
  sta mos8(EG)
  lda mos8(EG+1)
  adc \table\()_eh + \at,x
  sta mos8(EG+1)
.endif
.endm

.macro PAWN i, black         ; entry \i of the piece list
.Lpawn_\i\black:
  ldy plist + 16 * \black + \i
  lda board,y
  cmp #1 + 8 * \black
  bne .Lskip\@
  ldx st_sq+8,y
  lda st_sq,y
.if \black
  ora mos8(BP),x
  sta mos8(BP),x
.else
  ora mos8(WP),x
  sta mos8(WP),x
.endif
.Lskip\@:
.endm

.macro COLLECT black
  lda pcount + \black
  asl
  tax
  lda pawns\black-2,x
  sta mos8(D)
  lda pawns\black-1,x
  sta mos8(D+1)
  jmp (D)
.irp i, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1
  PAWN \i, \black
.endr
.Lpawn_0\black:
.endm

; one side's pawns on a rank: \own, those \behind and the \other side's, all of the other side's
; \ahead so far; \r = rank - 1, \rr = the same from its own side
.macro RANK own, behind, other, ahead, r, rr, black
  lda mos8(\own)
  beq .Lnone_\r\black
  tay
  ldx \ahead
  and st_free,x
  beq .Lblocked_\r\black  ; no passed pawn
  jmp .Lpassed_\r\black
.Lblocked_\r\black:
  tya
  and st_adj,y
  beq .Lapart_\r\black
  tax
  lda st_count,x
  tax
  ADDT st_phalanx, 9 * (\rr), \black
.Lapart_\r\black:
.if \rr
  ldx mos8(\behind)
  tya
  and st_adj,x
  beq .Lnone_\r\black
  tax
  lda st_count,x
  tax
  ADDT st_supported, 9 * (\rr), \black
.endif
.Lnone_\r\black:
  lda mos8(\other)
  beq .Lrest_\r\black
  tay
  and \ahead
  beq .Lsingle_\r\black
.if \black
  jsr doubled0
.else
  jsr doubled1
.endif
.Lsingle_\r\black:
  tya
  ora \ahead
  sta \ahead
.Lrest_\r\black:
.endm

.macro RANKPASSED own, r, rr, black   ; the rest of it: passed pawns A
.Lpassed_\r\black:
  ldx #16 * (\r + 2 - 2 * \black)
  jsr passed\black
  ADDT st_passed, 64 * (\rr), \black
  ldy mos8(STOP)
  lda board,y
  beq .Lopen_\r\black
  ldx #\rr
  jsr blocked\black
.Lopen_\r\black:
  lda mos8(MASK)
  bne .Lpassed_\r\black
  ldy mos8(\own)
  jmp .Lblocked_\r\black
.endm

; the first pawn of A, passed, whose next rank starts at X: STOP = the square before it, MASK = the
; rest, X = 8 * its distance from the own king + that from the other one
.macro PASSED black
passed\black:
  tay
  txa
  ora st_first,y
  sta mos8(STOP)
  lda st_rest,y
  sta mos8(MASK)
  lda plist + 16 * \black
  sec
  sbc mos8(STOP)
  tay
  lda st_dist8,y
  sta mos8(TMP)
  lda plist + 16 * (1 - \black)
  sec
  sbc mos8(STOP)
  tay
  lda mos8(TMP)
  ora st_dist,y
  tax
  rts
.endm

.macro SELDOM black
blocked\black:
  ADDT st_blocked, 0, \black
  rts
doubled\black:             ; A = these pawns; keeps Y
  tax
  and mos8(TWINS+\black)
  beq .Lsecond\@
  lda #0xff
  bne .Lnoted\@
.Lsecond\@:
  txa
  ora mos8(TWINS+\black)
.Lnoted\@:
  sta mos8(TWINS+\black)
  lda st_count,x
  tax
  ADDT st_doubled, 0, \black
  rts
.endm

; isolated pawns, and the pawns before the king: one and two ranks ahead of it (rows \near and \far
; of the pawns' bytes, by its rank), and files without one
.macro SHELTER black, first, all, near, far
  ldx \all
  lda st_adj,x
  eor #0xff
  and \all
  beq .Lnone\@
  ldy mos8(TWINS+\black)
  beq .Lcount\@
  tax
  and mos8(TWINS+\black)
  cpy #0xff
  tay
  lda st_count,x
  bcs .Lmany\@
  adc st_count,y
  tax
  bne .Lcounted\@
.Lmany\@:
  txa
  ldx #mos8(\first)
  jsr several
  tax
  bne .Lcounted\@
.Lcount\@:
  tax
  lda st_count,x
  tax
.Lcounted\@:
  ADDT st_isolated, 0, \black
.Lnone\@:
  ldy plist + 16 * \black
  ldx st_sq+0x88,y
.if \black
  bne .Lrank\@
  inx                     ; on ranks 0 and 1 no pawn can be ahead
.else
  cpx #7
  bne .Lrank\@
  dex
.endif
.Lrank\@:
  lda st_sq+0x80,y        ; the three files
  tay
  and mos8(\near),x
  sta mos8(TMP)
  tya
  sta mos8(MASK)
  eor mos8(TMP)
  and mos8(\far),x
  tay
  lda st_count,y
  ldy mos8(TMP)
  asl
  asl
  ora st_count16,y
  sta mos8(TMP)
  lda \all
  eor #0xff
  and mos8(MASK)
  tay
  lda st_count,y
  ora mos8(TMP)
  tax
  ADDT st_shelter, 0, \black
.endm

  .section .prg_rom_4.eval,"ax",@progbits
pawns0:
.irp i, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
  .2byte .Lpawn_\i\()0
.endr
pawns1:
.irp i, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15
  .2byte .Lpawn_\i\()1
.endr
  PASSED 0
  PASSED 1
  SELDOM 0
  SELDOM 1

several:                  ; A = the pawns of the 6 ranks from X on that stand on the files A
  sta mos8(MASK)
  lda #0
  sta mos8(TMP)
  lda #6
  sta mos8(STOP)
1:
  lda 0,x
  and mos8(MASK)
  tay
  lda st_count,y
  clc
  adc mos8(TMP)
  sta mos8(TMP)
  inx
  dec mos8(STOP)
  bne 1b
  rts

  .globl eval_structure6502
eval_structure6502:
.ifdef STATS
  inc n_pk
  bne 1f
  inc n_pk+1
  bne 1f
  inc n_pk+2
1:
.endif
  txa
  pha
  lda #0
.irp i, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13
  sta mos8(WP+\i)
.endr
  sta WALL
  sta BALL
  sta mos8(TWINS)
  sta mos8(TWINS+1)
  COLLECT 0
  COLLECT 1
  lda #0
  sta mos8(D+1)
  sta mos8(EG)
  sta mos8(EG+1)
  sta mos8(D)
.irp r, 5, 4, 3, 2, 1, 0
  RANK WP+\r, WP+\r-1, BP+\r, BALL, \r, \r, 0
.endr
.irp r, 0, 1, 2, 3, 4, 5
  RANK BP+\r, BP+\r+1, WP+\r, WALL, \r, 5-\r, 1
.endr
  SHELTER 0, WP, WALL, WP, WP+1
  SHELTER 1, BP, BALL, BP-2, BP-3
  pla
  tax
  lda mos8(D)
  sta pk_dl,x
  lda mos8(D+1)
  clc
  adc #8                  ; as the blend's tables want it: -2048..2047
  cmp #16
  bcs st_far
st_near:
  sta pk_dh,x
  lda mos8(EG)
  sta pk_el,x
  lda mos8(EG+1)
  sta pk_eh,x
  lda WALL
  sta pk_files,x
  lda BALL
  sta pk_files+PLIES,x
  lda #1
  sta pk_ok,x
  jmp ev_structured
st_far:
  asl                     ; carry: too low
  lda #0
  bcs 1f
  lda #0xff
1:
  sta pk_dl,x
  and #15
  bpl st_near             ; always

.irp r, 5, 4, 3, 2, 1, 0
  RANKPASSED WP+\r, \r, \r, 0
.endr
.irp r, 0, 1, 2, 3, 4, 5
  RANKPASSED BP+\r, \r, 5-\r, 1
.endr
