; The capture search, the evaluation's entry and the attack test for the NES engine in 6502
; assembly (llvm-mos). Each does what its C twin in engine.c (host build) does, so searches are
; identical node for node. All use only the caller-saved __rc2..__rc19 and leave bank 0 mapped.
;
; Assemble with --defsym STATS=1 to count evaluations (n_eval), as -DEVAL_STATS does in C.

MAX_PLY  = 24       ; engine.h
PLIES    = MAX_PLY + 1
F_EP     = 0x20
KING     = 6
LAZY     = 78       ; t_Lazy (engine.c checks these three)
DELTA    = 278      ; t_Delta
ROOM     = 768      ; 4 * (MAX_MOVES - GEN_ROOM)

; branch to \to if the signed 16-bit \a (lo, hi) >= \b
.macro IFGE alo, ahi, blo, bhi, to
  lda \alo
  cmp \blo
  lda \ahi
  sbc \bhi
  bvc .Lv\@
  eor #0x80
.Lv\@:
  bpl \to
.endm

; ---- u8 attacked(u8 sq, u8 by): does side `by` attack sq? ----
; (make6502.s counts on what it leaves alone)
SQ    = __rc11
GEO   = __rc12      ; atk_mask + 119 - SQ (page-aligned table): indexed by the attacker's square
I     = __rc14
S     = __rc15
M     = __rc16

.macro ATTACKERS by
  ldx mos8(pcount + \by)
.Lnext\@:
  dex
  bmi .Lno\@
  ldy plist + 16 * \by,x
  lda (mos8(GEO)),y
  beq .Lnext\@
  sta mos8(M)
  stx mos8(I)
  sty mos8(S)
  lda board,y
  and #7
  tax
  lda type_bits,x         ; (a pawn's, 2, is never in M)
  ldx mos8(I)
  and mos8(M)
  beq .Lnext\@
  and #0x38
  beq .Lyes\@             ; knight or king
  lda mos8(SQ)
  sec
  sbc mos8(S)
  clc
  adc #119
  tay
  lda atk_step,y          ; from the attacker to SQ
  sta mos8(M)
  lda mos8(S)
.Lwalk\@:
  clc
  adc mos8(M)
  tax
  ldy board,x
  beq .Lempty\@
  cpx mos8(SQ)
  beq .Lyes\@
  ldx mos8(I)
  bpl .Lnext\@            ; always
.Lempty\@:
  cpx mos8(SQ)            ; SQ itself may be empty (castling)
  bne .Lwalk\@
.Lyes\@:
  lda #1
  rts
.Lno\@:
  lda #0
  rts
.endm

  .section .text.attacked,"ax",@progbits
  .globl attacked
attacked:
  sta mos8(SQ)
  tay
  eor #0x77
  sta mos8(GEO)
  lda #mos16hi(atk_mask)
  sta mos8(GEO+1)
  txa
  bne 1f
  lda board-15,y
  cmp #1
  beq 2f
  lda board-17,y
  cmp #1
  beq 2f
  ATTACKERS 0
2:
  lda #1
  rts
1:
  lda board+15,y
  cmp #9
  beq 2b
  lda board+17,y
  cmp #9
  beq 2b
  ATTACKERS 1

; ---- s16 eval_window(void): the score of the position, in A (low) and X ----
; Window in ev_alpha and ev_beta, ply in ev_ply; ev_full = 0: only the estimate is wanted. In bank 2
; with its tables (bl_*); banks 4 and 3 have the pawn structure and the pieces (eval6502.s).
E     = __rc2
DLO   = __rc4       ; middlegame - endgame, low byte
MUL   = ev_mul      ; the page of bl_mul for the phase: its low byte stays 0
ROW   = ev_mul+2    ; the phase's row in the other tables
CORR  = __rc10      ; what the terms add
SUM   = __rc12      ; eval_pieces: the same in sixteenths
V     = emg         ; the tables' score, White's view: kept through all of it
FRAC  = eeg         ; sixteenths it lost

; Maps a bank; keeps A and X. EVAL_BANK (engine.c) also selects the register to write, 6, but
; it has done so once by any search's first evaluation, and nothing else selects another.
.ifdef NES
BANK_REG = 0x8001
.else                     ; tools/banksim.c
BANK_REG = 0xfff4
.endif
.macro BANK n
  ldy #\n
  sty BANK_REG
.endm

; back to the bank with the piece-square tables
.macro KINGBANK
  ldy mos8(king_bank)
  sty BANK_REG
.endm

.macro COUNT n
.ifdef STATS
  inc \n
  bne .Lc\@
  inc \n+1
  bne .Lc\@
  inc \n+2
.Lc\@:
.endif
.endm

  .section .text.eval_window,"ax",@progbits
ev_bare:
  KINGBANK
  lda #mos16lo(ev_special)
  sta __rc2
  lda #mos16hi(ev_special)
  sta __rc3
  jsr eval_bare
  tax
  beq 1f
  ldx mos8(ev_ply)        ; the correction, for the next ply
  lda corr,x
  sta corr+1,x
  lda corr+PLIES,x
  sta corr+PLIES+1,x
  lda ev_special
  ldx ev_special+1
  rts
1:
  BANK 2
  clc
  jmp ev_tables
ev_structure:
  BANK 4
  jmp eval_structure6502  ; and back, X kept
  .globl ev_structured
ev_structured:
  BANK 2
  jmp ev_shared
ev_pieces:
  BANK 3
  jmp eval_pieces6502
  .globl ev_total
ev_total:
  BANK 5
  jmp eval_total
  .globl ev_done
ev_done:
  KINGBANK
  rts
  .globl eval_window
eval_window:
  COUNT n_eval
  BANK 2
  jmp ev_start

  .section .prg_rom_2.eval,"ax",@progbits
ev_shapes:                ; piece codes that change it by moving, then by being taken
  .byte 0, 1, 0, 0, 0, 0, 1, 0, 0, 1, 0, 0, 0, 0, 1, 0
  .byte 0, 1, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0
  .fill 224               ; a null move "goes" off the board: entry OFFBOARD
ev_changed:
  ldx mos8(ev_ply)
ev_fresh:
  inx
  txa
  sta pk_ix,x
  lda #0
  sta pk_ok,x
  jmp ev_go
ev_start:
  ldx mos8(ev_ply)
  beq ev_fresh
  ; did the last move change the pawn structure or the kings' shelter?
  ldy mos8(usp)
  ldx u_to-1,y
  lda board,x
  tax
  lda u_flag-1,y
  and #7
  ora ev_shapes,x
  ldx u_cap-1,y
  ora ev_shapes+16,x
  bne ev_changed
  ldx mos8(ev_ply)
  lda pk_ix,x
  sta pk_ix+1,x
ev_go:
  lda #2
  cmp mos8(pcount)
  bcs ev_barej
  cmp mos8(pcount+1)
  bcc ev_tables
ev_barej:
  jmp ev_bare
ev_pawns:                 ; no pieces: the endgame score
  lda mos8(eg)
  sta mos8(V)
  lda mos8(eg+1)
  jmp ev_blended
ev_far:                   ; hold the difference to -2048..2047
  bmi 1f
  clc
  ldy #0xff
  lda #15
  bne ev_near
1:
  clc
  ldy #0
  tya
  beq ev_near
ev_tables:                ; carry clear
  ; the blend: endgame + (middlegame - endgame) * weight / 16, the product by table
  ldx mos8(phase)
  beq ev_pawns
  lda bl_row,x
  sta mos8(ROW)
  lda bl_row+128,x
  adc #mos16hi(bl_mul)
  sta mos8(MUL+1)
  sec
  lda mos8(mg)
  sbc mos8(eg)
  tay
  lda mos8(mg+1)
  sbc mos8(eg+1)
  clc
  adc #8
  cmp #16
  bcs ev_far
ev_near:                  ; carry clear
  sty mos8(DLO)
  ora mos8(ROW)
  tax
  lda (mos8(MUL)),y
  adc bl_lo,x
  tay
  lda bl_hi,x
  adc #0
  tax
  clc
  tya
  adc mos8(eg)
  sta mos8(V)
  txa
  adc mos8(eg+1)
ev_blended:
  sta mos8(V+1)
  ; add the correction, which the next ply also starts from, and take the side to move's view
  ldy mos8(ev_ply)
  lda corr,y
  sta corr+1,y
  clc
  adc mos8(V)
  sta mos8(E)
  lda corr+PLIES,y
  sta corr+PLIES+1,y
  adc mos8(V+1)
  sta mos8(E+1)
  ldx mos8(phase)
  lda mos8(side)
  bne 1f
  clc
  lda mos8(E)
  adc bl_tempo,x
  sta mos8(E)
  bcc 2f
  inc mos8(E+1)
  bcs 2f
1:
  sec
  lda bl_tempo,x
  sbc mos8(E)
  sta mos8(E)
  lda #0
  sbc mos8(E+1)
  sta mos8(E+1)
2:
  ldx mos8(ev_full)
  beq ev_est
  sec                     ; E - ev_beta >= LAZY?
  lda mos8(E)
  sbc mos8(ev_beta)
  tay
  lda mos8(E+1)
  sbc mos8(ev_beta+1)
  bvs 5f
  bmi 4f
  bne ev_est
  cpy #LAZY
  bcs ev_est
4:
  sec                     ; ev_alpha - E >= LAZY?
  lda mos8(ev_alpha)
  sbc mos8(E)
  tay
  lda mos8(ev_alpha+1)
  sbc mos8(E+1)
  bvs 6f
  bmi 7f
  bne ev_est
  cpy #LAZY
  bcs ev_est
7:
  jmp ev_all
5:                        ; the difference overflowed: the sign is wrong
  bpl 4b
  bmi ev_est
6:
  bpl 7b
ev_est:
  lda mos8(E)
  ldx mos8(E+1)
  jmp ev_done

  ; the terms: CORR = pawn structure and shelter blended, SUM = the sixteenths it and the tables lost
ev_all:
  COUNT n_full
  ldy mos8(phase)
  beq 1f
  lda mos8(DLO)
  and #15
  ora mos8(ROW)
  tax
  ldy bl_frac,x
1:
  sty mos8(FRAC)
  ldy mos8(ev_ply)
  ldx pk_ix+1,y
  lda pk_ok,x
  bne ev_shared
  jmp ev_structure
ev_shared:
  lda #0
  sta mos8(SUM)
  sta mos8(SUM+1)
  lda pk_files,x
  sta mos8(files)
  lda pk_files+PLIES,x
  sta mos8(files+1)
  lda pk_el,x
  sta mos8(CORR)
  lda pk_eh,x
  sta mos8(CORR+1)
  ldy mos8(phase)
  beq ev_go_pieces
  ldy pk_dl,x
  lda pk_dh,x             ; + 8
  ora mos8(ROW)
  tax
  clc
  lda mos8(CORR)
  adc bl_lo,x
  sta mos8(CORR)
  lda mos8(CORR+1)
  adc bl_hi,x
  sta mos8(CORR+1)
  clc
  lda (mos8(MUL)),y
  adc mos8(CORR)
  sta mos8(CORR)
  bcc 1f
  inc mos8(CORR+1)
  clc
1:
  tya
  and #15
  ora mos8(ROW)
  tax
  lda bl_frac,x
  adc mos8(FRAC)
  sta mos8(SUM)
ev_go_pieces:
  jmp ev_pieces

; ---- s16 qsearch6502(void): the capture search, its score in A (low) and X ----
; In: ev_alpha, ev_beta, ev_ply = the ply. What a level must remember across its children is in
; the q_ tables by ply: a level takes two bytes of the hardware stack and nothing else.
P     = __rc2       ; the current move, where pick wants it
FL    = __rc2       ; and then its parts, where try_q does
FROM  = __rc3
TO    = __rc4
CHK   = __rc7
D     = __rc6

  .section .prg_ram.qs,"aw",@nobits
q_alo:   .fill MAX_PLY
q_ahi:   .fill MAX_PLY
q_blo:   .fill MAX_PLY
q_bhi:   .fill MAX_PLY
q_slo:   .fill MAX_PLY  ; the static score
q_shi:   .fill MAX_PLY
q_minv:  .fill MAX_PLY  ; least victim worth taking
q_left:  .fill MAX_PLY  ; moves left
q_plo:   .fill MAX_PLY  ; the current one
q_phi:   .fill MAX_PLY
q_mlo:   .fill MAX_PLY  ; mtop to restore
q_mhi:   .fill MAX_PLY
ev_special: .fill 2

; X = the least victim (from X on) that could lift the score to alpha: skips those worth less than
; D = alpha - the static score (unsigned) - DELTA
.macro MINV
  lda mos8(D+1)
  beq .Lok\@              ; under 256: even a pawn could
.Lup\@:
  cpx #KING
  bcs .Lok\@
  lda gain_lo,x
  cmp mos8(D)
  lda gain_hi,x
  sbc mos8(D+1)
  bcs .Lok\@
  inx
  bne .Lup\@              ; always
.Lok\@:
.endm

  .section .rodata.qs,"a",@progbits
gain_lo: .byte 0, <(100+DELTA), <(320+DELTA), <(330+DELTA), <(500+DELTA), <(900+DELTA)
gain_hi: .byte 0, >(100+DELTA), >(320+DELTA), >(330+DELTA), >(500+DELTA), >(900+DELTA)

  .section .text.qs,"ax",@progbits
qs_time:
  lda #0
  jsr time_up
  tax
  beq qs_timed
  lda #1
  sta mos8(search_stop)
  lda #0
  tax
  rts
  .globl qsearch6502
qsearch6502:
  inc mos8(nodes)
  bne 1f
  inc mos8(nodes+1)
  bne 1f
  inc mos8(nodes+2)
1:
  lda mos8(nodes)
  and time_mask
  beq qs_time
qs_timed:
  ldy #0
  lda mos8(ev_ply)
  cmp #MAX_PLY - 1
  bcs 1f
  tsx
  cpx #56                 ; stack_low()
  bcc 1f
  iny
1:
  sty mos8(ev_full)
  jsr eval_window
  sta mos8(P)             ; the static score
  stx mos8(P+1)
  ldy mos8(ev_full)
  beq qs_stand
  IFGE mos8(P), mos8(P+1), mos8(ev_beta), mos8(ev_beta+1), qs_stand
  ldy mos8(ev_ply)
  lda mos8(P)
  sta q_slo,y
  lda mos8(P+1)
  sta q_shi,y
  lda mos8(ev_beta)
  sta q_blo,y
  lda mos8(ev_beta+1)
  sta q_bhi,y
  lda mos8(ev_alpha)
  sec
  sbc mos8(P)
  sta mos8(D)
  lda mos8(ev_alpha+1)
  sbc mos8(P+1)
  sta mos8(D+1)
  bvc 2f
  eor #0x80
2:
  bmi 3f
  lda mos8(ev_alpha)
  sta q_alo,y
  lda mos8(ev_alpha+1)
  sta q_ahi,y
  jmp 4f
qs_stand:
  lda mos8(P)
  ldx mos8(P+1)
  rts
3:                        ; the static score beats alpha
  lda mos8(P)
  sta q_alo,y
  lda mos8(P+1)
  sta q_ahi,y
  lda #0
  sta mos8(D+1)
4:
  lda #mos16lo(mv + ROOM) ; room for the moves? (mtop > mv + ROOM: no)
  cmp mos8(mtop)
  lda #mos16hi(mv + ROOM)
  sbc mos8(mtop+1)
  bcs 5f
  lda q_alo,y
  ldx q_ahi,y
  rts
5:
  ldx #1
  MINV
  txa
  sta q_minv,y
  sta mos8(gen_minv)
  lda #1
  sta mos8(gen_safe)
  lda mos8(mtop)
  sta q_plo,y
  sta q_mlo,y
  lda mos8(mtop+1)
  sta q_phi,y
  sta q_mhi,y
  jsr gen_captures
  lda #0
  sta mos8(gen_minv)
  sta mos8(gen_safe)
  ldy mos8(ev_ply)
  lda mos8(mtop)          ; how many: (mtop - P) / 4
  sec
  sbc q_plo,y
  sta mos8(D)
  lda mos8(mtop+1)
  sbc q_phi,y
  lsr
  ror mos8(D)
  lsr
  ror mos8(D)
  lda mos8(D)
  sta q_left,y
  bne 6f
  jmp qs_done
6:
  ldx mos8(usp)
  lda u_check-1,x
  cmp #2
  bne 7f
  jsr late_check
  ldy mos8(ev_ply)
7:
  lda q_left,y
  jmp qs_move

qs_next:
  ldy mos8(ev_ply)
qs_skip:
  lda q_plo,y
  clc
  adc #4
  sta q_plo,y
  bcc 1f
  lda q_phi,y
  adc #0                  ; carry set
  sta q_phi,y
1:
  lda q_left,y
  sec
  sbc #1
  sta q_left,y
  bne qs_move
  jmp qs_done
qs_move:                  ; Y = the ply, A = moves left
  ldx q_plo,y
  stx mos8(P)
  ldx q_phi,y
  stx mos8(P+1)
  jsr pick
  ldy #1
  lda (mos8(P)),y
  sta mos8(TO)
  tax
  iny
  lda (mos8(P)),y
  pha
  ldy #0
  lda (mos8(P)),y
  sta mos8(FROM)
  pla
  sta mos8(FL)
  and #7
  bne 1f
  lda board,x             ; is the victim still worth it? (none there: en passant)
  and #7
  bne 2f
  lda #1
2:
  ldy mos8(ev_ply)
  cmp q_minv,y
  bcc qs_skip
1:
  ldy mos8(usp)
  lda u_check-1,y
  sta mos8(CHK)
  jsr try_q
  beq qs_next             ; illegal
  ldy mos8(ev_ply)         ; the child's window: -beta, -alpha
  sec
  lda #0
  sbc q_blo,y
  sta mos8(ev_alpha)
  lda #0
  sbc q_bhi,y
  sta mos8(ev_alpha+1)
  sec
  lda #0
  sbc q_alo,y
  sta mos8(ev_beta)
  lda #0
  sbc q_ahi,y
  sta mos8(ev_beta+1)
  inc mos8(ev_ply)
  jsr qsearch6502
  dec mos8(ev_ply)
  eor #0xff               ; the move's score, kept in ev_alpha
  clc
  adc #1
  sta mos8(ev_alpha)
  txa
  eor #0xff
  adc #0
  sta mos8(ev_alpha+1)
  jsr undo_q
  ldy mos8(ev_ply)
  lda mos8(search_stop)
  bne qs_done
  lda q_alo,y
  cmp mos8(ev_alpha)
  lda q_ahi,y
  sbc mos8(ev_alpha+1)
  bvc 4f
  eor #0x80
4:
  bmi 5f
  jmp qs_skip             ; no better than alpha
5:
  lda mos8(ev_alpha)
  sta q_alo,y
  cmp q_blo,y
  lda mos8(ev_alpha+1)
  sta q_ahi,y
  sbc q_bhi,y
  bvc 6f
  eor #0x80
6:
  bpl qs_done             ; a cutoff
  lda mos8(ev_alpha)
  sec
  sbc q_slo,y
  sta mos8(D)
  lda mos8(ev_alpha+1)
  sbc q_shi,y
  sta mos8(D+1)
  ldx q_minv,y
  MINV
  txa
  sta q_minv,y
  jmp qs_skip
qs_done:
  lda q_mlo,y
  sta mos8(mtop)
  lda q_mhi,y
  sta mos8(mtop+1)
  lda q_alo,y
  ldx q_ahi,y
  rts
