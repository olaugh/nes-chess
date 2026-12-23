; Making and unmaking moves, and whether they are legal and give check, for the NES engine in 6502
; assembly (llvm-mos). Same effect as the C in engine.c (host build): undo record, board, piece
; lists, piece-square totals (mg, eg) and phase, castling rights, en passant, halfmove clock,
; side, Zobrist key and repetition key.
; Pieces come with a page each in pst_page and zob_page (tables.h), indexed by board square.
;
; Here a move is tested before it is made. The key is left to a call of its own, hash_move6502,
; as most moves of the main search lead straight to the capture search, which never reads it.
;
;   try_main, try_q: make the move FROM, TO, FL (flag) if it is legal, given CHK, the mover's
;     entry of u_check: A = 1, or 0 and nothing changed (the Z flag tells too). Notes in u_check
;     whether it gives check.
;   undo_main, undo_q: take the last move back (undo_main all but the key)
; u_check: 0 no check, $80 + the square of the only checker, $ff two of them, 1 not known which,
; 2 not known whether (after try_q)
;
; Uses the caller-saved __rc2..__rc19 only.

FL    = __rc2
FROM  = __rc3
TO    = __rc4
P     = __rc5      ; moving piece
CAP   = __rc6      ; captured piece
CHK   = __rc7
KS    = __rc8      ; the king looked at
STP   = __rc9
PC    = __rc10     ; piece of a piece operation
SQ    = __rc11     ; its square (attacked in qs6502.s uses __rc11 to 16)
T     = __rc14
LINES = __rc15
PTR   = page0      ; the page of a piece in a table: its low byte is always 0,
PTR2  = page8      ; and 8 here (engine_init)

F_DOUBLE = 0x10
F_EP     = 0x20
F_CASTLE = 0x40
NOSQ     = 0x80
OFF      = 0xff
KING     = 6
QUEEN    = 5
KING_SETS = 25         ; tables.h, engine.c (which checks them)
KING_BANK = 8
OLD_EP   = 0x08     ; in u_flag: u_ep has a square to restore
OLD_CASTLE = 0x80   ; and u_castle rights

  .section .rodata.make_phase_inc,"a",@progbits
phase_inc:
  .byte 0, 0, 1, 1, 2, 4, 0, 0
; the pages by piece (colour bit 3, type 1..6)
.macro PAGES table
  .2byte 0
.irp k, 0, 1, 2, 3, 4, 5
  .2byte \table + 256 * \k
.endr
  .2byte 0, 0
.irp k, 6, 7, 8, 9, 10, 11
  .2byte \table + 256 * \k
.endr
  .2byte 0
.endm
.ifndef NES                ; the simulator has them in place of ev_page, which only bank 3 uses
.set pst_page, ev_page
.endif
pst_pages: PAGES pst_page
zob_pages: PAGES zob_page

; key ^= 3 bytes of table at index y (absolute,y)
.macro XORKEYTAB table
  lda \table,y
  eor mos8(key)
  sta mos8(key)
  lda \table+1,y
  eor mos8(key+1)
  sta mos8(key+1)
  lda \table+2,y
  eor mos8(key+2)
  sta mos8(key+2)
.endm

; PTR and PTR2 = the page of `table` for piece A, plus 0 and 8; keeps X
.macro PAGE table
  asl
  tay
  lda \table+1,y
  sta mos8(PTR+1)
  sta mos8(PTR2+1)
.endm

; key ^= the piece's bytes for square \sq
.macro XORPIECE sq
  ldy mos8(\sq)
  lda (mos8(PTR)),y
  eor mos8(key)
  sta mos8(key)
  lda (mos8(PTR2)),y
  eor mos8(key+1)
  sta mos8(key+1)
  tya
  ora #0x80
  tay
  lda (mos8(PTR)),y
  eor mos8(key+2)
  sta mos8(key+2)
.endm

; \var += or -= the piece's value at Y
.macro ADDV var
  lda mos8(\var)
  clc
  adc (mos8(PTR)),y
  sta mos8(\var)
  lda mos8(\var+1)
  adc (mos8(PTR2)),y
  sta mos8(\var+1)
.endm
.macro SUBV var
  lda mos8(\var)
  sec
  sbc (mos8(PTR)),y
  sta mos8(\var)
  lda mos8(\var+1)
  sbc (mos8(PTR2)),y
  sta mos8(\var+1)
.endm


; the piece on X (a piece of side \c) off its list, whose last entry takes its slot; keeps X
.macro UNLIST c
  dec mos8(pcount + \c)
  ldy mos8(pcount + \c)
  lda plist + 16 * (\c),y
  sta mos8(T)
  ldy pindex,x
  sta plist + 16 * (\c),y
  tya
  ldy mos8(T)
  sta pindex,y
.endm

; a piece of side \c on X: on the end of its list; keeps X
.macro ENLIST c
  ldy mos8(pcount + \c)
  inc mos8(pcount + \c)
  txa
  sta plist + 16 * (\c),y
  tya
  sta pindex,x
.endm

; the piece on X goes to Y (empty): board and list of side \c
.macro RELIST c
  lda board,x
  sta board,y
  lda #0
  sta board,x
  lda pindex,x
  sta pindex,y
  tax
  tya
  sta plist + 16 * (\c),x
.endm

; mg, eg +- the piece's values on square \sq (PTR set)
.macro ADDPST sq
  ldy mos8(\sq)
  ADDV mg
  tya
  ora #0x80
  tay
  ADDV eg
.endm
.macro SUBPST sq
  ldy mos8(\sq)
  SUBV mg
  tya
  ora #0x80
  tay
  SUBV eg
.endm

  .section .text.make6502,"ax",@progbits

; ---- piece operations for the rarer moves; none touches the key ----

; X = square, A = piece: board, list, mg, eg, phase
put_piece_x:
  stx mos8(SQ)
  sta mos8(PC)
  sta board,x
  cmp #8
  bcs 1f
  ENLIST 0
  jmp 2f
1:
  ENLIST 1
2:
  lda mos8(PC)
  PAGE pst_pages
  ADDPST SQ
  lda mos8(PC)
  and #7
  tax
  lda mos8(phase)
  clc
  adc phase_inc,x
  sta mos8(phase)
  rts

; the piece on X there: the same off
del_piece_x:
  stx mos8(SQ)
  lda board,x
  sta mos8(PC)
  cmp #8
  lda #0
  sta board,x
  bcs 1f
  UNLIST 0
  jmp 2f
1:
  UNLIST 1
2:
  lda mos8(PC)
  tax
  and #7
  tay
  lda mos8(phase)
  sec
  sbc phase_inc,y
  sta mos8(phase)
  txa
  PAGE pst_pages
  SUBPST SQ
  rts

; key ^= piece A on SQ
hash_piece:
  PAGE zob_pages
  XORPIECE SQ
  rts

; void put_piece(u8 sq, u8 p): with the key, for setting up a position
  .globl put_piece
put_piece:
  stx mos8(PC)
  tax
  lda mos8(PC)
  jsr put_piece_x
  lda mos8(PC)
  jmp hash_piece

; X = the square of the rook in the castling move FROM, TO, Y = where it goes
rook_squares:
  ldx mos8(FROM)
  ldy mos8(FROM)
  cpx mos8(TO)
  bcs 1f
  inx                     ; king side: from + 3 to from + 1
  inx
  inx
  iny
  rts
1:
  dex                     ; queen side: from - 4 to from - 1
  dex
  dex
  dex
  dey
  rts

; ---- is the move legal? ----
; The start of \name: on to no_move if it is not, else CHK = 0, or 1 if only making it will tell.
; Keeps FL, FROM, TO.

; Y = the geometry (atk_mask, atk_step) of \sq seen from the king, KS - \sq
.macro FROMKING sq
  lda mos8(\sq)
  eor #0x77               ; 119 - \sq
  clc
  adc mos8(KS)
  tay
.endm

.macro TRY name
.Llg_king\@:              ; is the square it goes to attacked, with it gone from the old one?
  tay
  lda board,y
  sta mos8(P)
  lda #0
  sta board,y
  lda mos8(side)
  eor #1
  tax
  lda mos8(TO)
  jsr attacked
  ldy mos8(FROM)
  ldx mos8(P)
  pha
  txa
  sta board,y
  pla
  cmp #1                  ; carry: attacked
  bcs .Llg_no\@
  ldy #0
  jmp .Llg_go\@
.Llg_full\@:
  ldy #1
  jmp .Llg_go\@
.Llg_check\@:
  ldy mos8(CHK)
  bpl .Llg_full\@
  iny
  beq .Llg_no\@           ; two checkers: only the king can move
  and #0x7f
  sta mos8(CHK)
  cmp mos8(TO)
  beq .Llg_pin\@          ; takes the checker
  FROMKING CHK            ; or in between: the same way from the king, and nearer
  lda atk_step,y
  beq .Llg_no\@
  sta mos8(STP)
  FROMKING TO
  lda atk_step,y
  cmp mos8(STP)
  bne .Llg_no\@
  tay
  bmi 1f                  ; the way from the checker to the king: up or down?
  lda mos8(CHK)
  cmp mos8(TO)
  bcc .Llg_pin\@
  bcs .Llg_no\@
1:
  lda mos8(TO)
  cmp mos8(CHK)
  bcc .Llg_pin\@
.Llg_no\@:
  jmp no_move
  .globl \name
\name:
  lda plist
  ldx mos8(side)
  beq 1f
  lda plist+16
1:
  sta mos8(KS)
  cmp mos8(FROM)
  beq .Llg_king\@
  lda mos8(FL)
  and #F_EP
  bne .Llg_full\@
  lda mos8(CHK)
  bne .Llg_check\@
.Llg_pin\@:               ; is it pinned? If so it must stay on the line
  FROMKING FROM
  lda atk_mask,y
  and #0x18
  beq .Llg_yes\@
  sta mos8(LINES)
  lda atk_step,y          ; towards the king
  sta mos8(STP)
  lda mos8(KS)
2:
  sec
  sbc mos8(STP)
  tax
  ldy board,x
  beq 2b
  cpx mos8(FROM)
  bne .Llg_yes\@          ; another piece comes first
3:
  sec
  sbc mos8(STP)
  tax
  ldy board,x
  beq 3b
  cpy #OFF
  beq .Llg_yes\@
  tya
  and #7
  tax
  lda mos8(LINES)
  ora #0x20               ; a queen fits either
  and type_bits,x
  beq .Llg_yes\@
  tya                     ; ours or theirs?
  lsr
  lsr
  lsr
  eor mos8(side)
  beq .Llg_yes\@
  FROMKING TO
  lda atk_step,y
  cmp mos8(STP)
  bne .Llg_no\@
.Llg_yes\@:
  ldy #0
.Llg_go\@:
  sty mos8(CHK)
.endm

; ---- make ----

; the undo record common to all; X = usp after. The totals after the move have their place in the
; next record, and nothing brings mg and eg back when it is unmade (see load_totals).
.macro RECORD
  ldx mos8(usp)
  lda mos8(FROM)
  sta u_from,x
  lda mos8(TO)
  sta u_to,x
  lda mos8(FL)
  sta u_flag,x
  lda mos8(ep)
  bmi .Lnoep\@
  jsr mk_oldep
.Lnoep\@:
.endm

; the old square for en passant: noted in the flag as OLD_EP. X = usp
mk_oldep:
  sta u_ep,x
  lda #NOSQ
  sta mos8(ep)
  lda mos8(FL)
  ora #OLD_EP
  sta mos8(FL)
  sta u_flag,x
  rts

; \to = \from - the piece's value at Y, by bytes (PTR set)
.macro SUBFROM from0, from1, to
  lda \from0,x
  sec
  sbc (mos8(PTR)),y
  sta mos8(\to)
  lda \from1,x
  sbc (mos8(PTR2)),y
  sta mos8(\to+1)
.endm
; \var += that, also into \u0, \u1
.macro ADDBOTH var, u0, u1
  lda mos8(\var)
  clc
  adc (mos8(PTR)),y
  sta mos8(\var)
  sta \u0,x
  lda mos8(\var+1)
  adc (mos8(PTR2)),y
  sta mos8(\var+1)
  sta \u1,x
.endm

; the move itself, FROM to TO, for the side \c; X = usp. Notes P and CAP.
.macro MOVE c
  ldy mos8(TO)
  lda board,y
  sta mos8(CAP)
  sta u_cap,x
  bne .Lcap\@
  jmp .Lquiet\@
.Lqueen\@:                ; first the whole move, as if called from here
  jsr .Lcap2\@
  jmp kings_queen
.Lcap\@:
  lda mos8(phase)
  sta u_phase,x
  ldy mos8(CAP)           ; off the totals
  cpy #QUEEN + 8 - 8 * (\c)
  beq .Lqueen\@
.Lcap2\@:
  sec
  sbc phase_inc - 8 + 8 * (\c),y
  sta mos8(phase)
  tya
  PAGE pst_pages
  ldy mos8(TO)
  SUBFROM u_mg0, u_mg1, mg
  tya
  ora #0x80
  tay
  SUBFROM u_eg0, u_eg1, eg
  ldx mos8(TO)
  UNLIST 1 - \c
  ldx mos8(usp)
  ldy mos8(FROM)
  lda board,y
  sta mos8(P)
  cmp #KING + 8 * (\c)
  beq .Lking\@
.Ltake\@:
  PAGE pst_pages
  SUBPST FROM
  jmp .Lto\@
.Lking\@:
  jsr .Ltake\@
  jmp kings_moved
.Lking2\@:
  jsr .Lquiet2\@
  jmp kings_moved
.Lquiet\@:
  ldy mos8(FROM)
  lda board,y
  sta mos8(P)
  cmp #KING + 8 * (\c)
  beq .Lking2\@
.Lquiet2\@:
  PAGE pst_pages
  ldy mos8(FROM)
  SUBFROM u_mg0, u_mg1, mg
  tya
  ora #0x80
  tay
  SUBFROM u_eg0, u_eg1, eg
.Lto\@:
  ldy mos8(TO)
  ADDBOTH mg, u_mg0+1, u_mg1+1
  tya
  ora #0x80
  tay
  ADDBOTH eg, u_eg0+1, u_eg1+1
  ldx mos8(FROM)
  lda #0
  sta board,x
  ldy pindex,x
  ldx mos8(TO)
  lda mos8(P)
  sta board,x
  tya
  sta pindex,x
  txa
  sta plist + 16 * (\c),y
.endm

mk_ep:                    ; en passant: the captured pawn is beside TO
  jsr ep_square
  lda board,x
  ldy mos8(usp)
  sta u_cap,y
  sta mos8(CAP)
  lda mos8(phase)
  sta u_phase,y
  jmp del_piece_x
ep_square:                ; X = the square of the pawn that TO takes en passant (side: the taker)
  lda #0xf0
  ldx mos8(side)
  beq 1f
  lda #16
1:
  clc
  adc mos8(TO)
  tax
  rts
; what else a move with a flag does, after MOVE; the side has not changed yet
mk_special:
  jsr mk_kind
  lda mos8(FL)
  and #7
  beq 1f
  jsr new_queens          ; a promotion, perhaps to a first queen
1:
  ldx mos8(usp)
  inx
; the totals to their place, record X
  .globl store_totals
store_totals:
  lda mos8(mg)
  sta u_mg0,x
  lda mos8(mg+1)
  sta u_mg1,x
  lda mos8(eg)
  sta u_eg0,x
  lda mos8(eg+1)
  sta u_eg1,x
  rts
mk_kind:
  lda mos8(FL)
  and #7
  beq 1f
  ldx mos8(usp)           ; promotion
  lda mos8(CAP)
  bne 2f
  lda mos8(phase)
  sta u_phase,x
2:
  ldx mos8(TO)
  jsr del_piece_x
  lda mos8(side)
  asl
  asl
  asl
  sta mos8(T)
  lda mos8(FL)
  and #7
  ora mos8(T)
  ldx mos8(TO)
  jmp put_piece_x
1:
  lda mos8(FL)
  and #F_DOUBLE
  beq 3f
  lda mos8(FROM)
  clc
  adc mos8(TO)
  lsr
  sta mos8(ep)
  rts
3:
  lda mos8(FL)
  and #F_EP
  beq 5f
  jmp mk_ep
5:
  lda mos8(FL)
  and #F_CASTLE
  bne 4f
  rts
4:
  jsr rook_squares
  stx mos8(SQ)
  sty mos8(T)
  lda mos8(side)
  bne 5f
  RELIST 0
  jmp 6f
5:
  RELIST 1
6:
  ldx mos8(T)
  lda board,x
  PAGE pst_pages
  SUBPST SQ
  ADDPST T
  rts
; an illegal move: 0, but the lists get the order that making and unmaking it (as the C does)
; leaves them in, or the order of later moves would differ
no_move:
  ldx mos8(TO)
  lda board,x
  beq 1f
  jsr to_end
1:
  lda mos8(FL)
  and #7
  beq 2f
  ldx mos8(FROM)
  lda board,x
  jsr to_end
2:
  lda #0
  rts
to_end:                   ; the piece A on X goes to the end of its list
  cmp #8
  bcs 1f
  UNLIST 0
  ENLIST 0
  rts
1:
  UNLIST 1
  ENLIST 1
  rts

; after the move: turn over to the other side
.macro FINISH undo
  lda mos8(FL)
  beq 1f
  jsr mk_special
1:
  lda mos8(side)
  eor #1
  sta mos8(side)
  inc mos8(usp)
  lda mos8(CHK)
  beq 2f
  jsr own_king            ; only now can we tell whether it was legal
  beq 2f
  jsr \undo
  lda #0
  rts
2:
.endm

; In the capture search nothing reads the key, castling rights, the halfmove clock or the
; repetition history, and castling is never generated, so try_q leaves them alone and undo_q has
; nothing to restore there. En passant stays exact (an evasion can be a double push). Many
; positions of the capture search end with their static score, so it is left to the others to
; call late_check.
  TRY try_q
  RECORD
  lda mos8(side)
  beq 1f
  jmp 2f
1:
  MOVE 0
  jmp 3f
2:
  MOVE 1
3:
  FINISH undo_q
  ldx mos8(usp)
  lda #2
  sta u_check-1,x
  rts

  TRY try_main
  RECORD
  lda mos8(halfmove)
  sta u_half,x
  lda mos8(side)
  beq 1f
  jmp 2f
1:
  MOVE 0
  jmp 3f
2:
  MOVE 1
3:
  inc mos8(halfmove)      ; 0 after a capture or a pawn move
  lda mos8(CAP)
  bne 4f
  lda mos8(P)
  and #7
  cmp #1
  bne 5f
4:
  lda #0
  sta mos8(halfmove)
5:
  lda mos8(castle)
  beq 6f
  ldx mos8(FROM)
  and castle_mask,x
  ldx mos8(TO)
  and castle_mask,x
  cmp mos8(castle)
  beq 6f
  ldx mos8(usp)
  ldy mos8(castle)
  sta mos8(castle)
  tya
  sta u_castle,x
  lda u_flag,x
  ora #OLD_CASTLE
  sta u_flag,x
6:
  inc mos8(hply)
  FINISH undo_main
  jmp gives_check

own_king:                 ; is the king of the side that just moved attacked? Z = no
  lda plist
  ldx mos8(side)
  bne 1f
  lda plist+16
1:
  jsr attacked
  cmp #0
  rts

; ---- does the move just made (FROM, TO, P, FL) give check? Notes it in u_check; A = 1 ----

; X = the slider (of the side that moved) that leaving FROM opened a line for, or on to \no
.macro OPENED no
  FROMKING FROM
  lda atk_mask,y
  and #0x18
  beq \no
  sta mos8(LINES)
  lda atk_step,y          ; towards the king
  sta mos8(STP)
  lda mos8(KS)            ; from the king out, through the square left
.Lwalk\@:
  sec
  sbc mos8(STP)
  tax
  ldy board,x
  beq .Lwalk\@
  cpy #OFF
  beq \no
  tya
  lsr
  lsr
  lsr
  cmp mos8(side)
  beq \no
  tya
  and #7
  tay
  lda mos8(LINES)
  ora #0x20               ; a queen fits either
  and type_bits,y
  beq \no
.endm

  .globl late_check
late_check:               ; the same for the last move made, from its record
  ldx mos8(usp)
  lda u_from-1,x
  sta mos8(FROM)
  ldy u_to-1,x
  sty mos8(TO)
  lda u_flag-1,x
  sta mos8(FL)
  lda board,y
  sta mos8(P)
  jmp gives_check
gc_general:
  lda mos8(side)
  eor #1
  tax
  lda mos8(KS)
  jsr attacked            ; 1: do not look which piece it is
  jmp gc_set
gives_check:
  lda plist
  ldx mos8(side)
  beq 1f
  lda plist+16
1:
  sta mos8(KS)
  lda mos8(FL)
  and #F_EP + F_CASTLE + 7
  bne gc_general
  lda mos8(P)
  and #7
  cmp #1
  beq gc_pawn
  tax
  FROMKING TO
  lda atk_mask,y
  and type_bits,x
  beq gc_lines
  and #0x38
  beq gc_direct           ; knight: no line to be blocked (a king never fits)
  lda atk_step,y
  sta mos8(STP)
  lda mos8(TO)
2:
  clc
  adc mos8(STP)
  tax
  ldy board,x
  beq 2b
  cpx mos8(KS)
  bne gc_lines
gc_direct:
  OPENED gc_one
  cpx mos8(TO)
  beq gc_one              ; the same piece, moved along the line
  lda #0xff
  bne gc_set              ; always
gc_one:
  lda mos8(TO)
  ora #0x80
  bne gc_set              ; always
gc_pawn:
  lda mos8(KS)
  sec
  sbc mos8(TO)
  ldx mos8(side)          ; Black to move: White's pawn looks up
  bne 3f
  eor #0xff
  clc
  adc #1
3:
  cmp #15
  beq gc_direct
  cmp #17
  beq gc_direct
gc_lines:
  OPENED gc_none
  txa
  ora #0x80
  bne gc_set              ; always
gc_none:
  lda #0
gc_set:
  ldx mos8(usp)
  sta u_check-1,x
  lda #1
  rts

; ---- unmake ----

; the move of side \c back, Y = usp
.macro BACK c
  ldx u_to,y
  lda u_from,y
  sta mos8(FROM)
  lda u_cap,y
  sta mos8(CAP)
  beq .Lquiet\@
  cmp #QUEEN + 8 - 8 * (\c)
  beq .Lqueen\@
.Lcap\@:
  lda u_phase,y
  sta mos8(phase)
.Lquiet\@:
  ldy mos8(FROM)
  lda board,x
  cmp #KING + 8 * (\c)
  beq .Lking\@
.Lmove\@:
  sta board,y
  lda pindex,x
  sta pindex,y
  tay
  lda mos8(FROM)
  sta plist + 16 * (\c),y
  lda mos8(CAP)
  sta board,x
  beq .Ldone\@
  ENLIST 1 - \c
.Ldone\@:
  rts
.Lqueen\@:                ; first the rest, as if called from here
  jsr .Lcap\@
  jmp back_queened
.Lking\@:
  jsr .Lmove\@
  jmp back_king
.endm

.macro UNDO
  lda mos8(side)
  eor #1
  sta mos8(side)
  tax
  lda u_flag,y
  bne 2f
  txa
  bne 1f
  BACK 0
2:
  jmp undo_special
1:
  BACK 1
.endm

  .globl undo_main
undo_main:
  dec mos8(usp)
  ldy mos8(usp)
  lda u_half,y
  sta mos8(halfmove)
  dec mos8(hply)
  jmp undo_rest
  .globl undo_q
undo_q:
  dec mos8(usp)
  ldy mos8(usp)
undo_rest:
  UNDO

undo_special:             ; with a flag (A); Y = usp
  sta mos8(FL)
  ldx #NOSQ
  and #OLD_EP
  beq 1f
  ldx u_ep,y
1:
  stx mos8(ep)
  lda mos8(FL)
  bpl 1f
  ldx u_castle,y
  stx mos8(castle)
1:
  ldx u_from,y
  stx mos8(FROM)
  ldx u_to,y
  stx mos8(TO)
  lda mos8(FL)
  and #F_EP
  beq 1f
  jsr undo_plain          ; board[TO] = the captured pawn: put it where it was
  lda #0
  sta board,x
  jsr ep_square
  lda mos8(CAP)
  sta board,x
  tya                     ; its slot in the list (ENLIST)
  sta pindex,x
  txa
  ldx mos8(side)
  beq 2f
  sta plist,y
  rts
2:
  sta plist+16,y
  rts
1:
  lda mos8(FL)
  and #7
  beq 3f
  lda u_phase,y           ; promotion: back to a pawn, at the end of the list
  sta mos8(phase)
  lda mos8(side)
  asl
  asl
  asl
  ora #1
  sta board,x
  lda mos8(side)
  bne 4f
  UNLIST 0
  ENLIST 0
  jmp 5f
4:
  UNLIST 1
  ENLIST 1
5:
  jsr undo_plain
  jmp back_queen
3:
  lda mos8(FL)
  and #F_CASTLE
  beq undo_plain
  jsr undo_plain
  jsr rook_squares        ; the rook back, from Y to X
  stx mos8(T)
  tya
  tax
  ldy mos8(T)
  lda mos8(side)
  bne 5f
  RELIST 0
  rts
5:
  RELIST 1
  rts
undo_plain:
  ldy mos8(usp)
  lda mos8(side)
  bne 6f
  BACK 0
6:
  BACK 1

; ---- the tables of the kings' regions ----
; king_bank is the bank whose copy of pst_page goes with where the kings are and whether there is
; a queen (king_region and KING_* in tables.h); any_queen is that last part of the number.
; After a legal move that may change it, it is worked out again, and the totals are added up afresh
; from the new tables. After unmaking one, the old bank is mapped.

; any_queen from the piece lists
queens:
  ldx mos8(pcount)
1:
  dex
  beq 2f
  ldy plist,x
  lda board,y
  cmp #5
  bne 1b
  beq 4f
2:
  ldx mos8(pcount+1)
1:
  dex
  beq 3f
  ldy plist+16,x
  lda board,y
  cmp #13
  bne 1b
4:
  lda #KING_SETS
  bne 5f
3:
  lda #0
5:
  sta any_queen
  rts

; A = the bank for the position
.macro WHICH
  ldy plist
  ldx plist+16
  lda king_region,y
  clc
  adc king_region+8,x
  adc any_queen
  adc #KING_BANK
.endm
; map bank A
.macro MAPBANK
  sta mos8(king_bank)
.ifdef NES
  ldy #6
  sty 0x8000
  sta 0x8001
.else                     ; tools/banksim.c: where to, and which
  ldy pst_pages+3
  sty 0xfff6
  sta 0xfff4
.endif
.endm

; after a move that took a queen, or a king's: A = 1 if it was legal (0: nothing has changed), and is kept
kings_queen:
  cmp #0
  beq 1f
  jsr new_queens
kings_store:
  ldx mos8(usp)
  jsr store_totals
  lda #1
1:
  rts
kings_moved:
  cmp #0
  beq 1b
  jsr new_kings
  jmp kings_store
new_queens:
  jsr queens
new_kings:
  WHICH
  cmp mos8(king_bank)
  bne fresh_map
  rts
; for setting up a position
  .globl king_setup
king_setup:
  jsr queens
  WHICH
fresh_map:
  MAPBANK
; mg and eg = the values of all pieces
SUML  = __rc10
SUMH  = __rc11
ESUML = __rc12
ESUMH = __rc13
  lda #0
  sta mos8(SUML)
  sta mos8(SUMH)
  sta mos8(ESUML)
  sta mos8(ESUMH)
  ldx mos8(pcount)
  dex
1:
  ldy plist,x
  jsr fresh_add
  bpl 1b
  ldx mos8(pcount+1)
  dex
1:
  ldy plist+16,x
  jsr fresh_add
  bpl 1b
  lda mos8(SUML)
  sta mos8(mg)
  lda mos8(SUMH)
  sta mos8(mg+1)
  lda mos8(ESUML)
  sta mos8(eg)
  lda mos8(ESUMH)
  sta mos8(eg+1)
  rts
fresh_add:                ; the piece on Y; counts X down
  stx mos8(T)
  lda board,y
  asl
  tax
  lda pst_pages+1,x
  sta mos8(PTR+1)
  sta mos8(PTR2+1)
  clc
  lda (mos8(PTR)),y
  adc mos8(SUML)
  sta mos8(SUML)
  lda (mos8(PTR2)),y
  adc mos8(SUMH)
  sta mos8(SUMH)
  tya
  ora #0x80
  tay
  clc
  lda (mos8(PTR)),y
  adc mos8(ESUML)
  sta mos8(ESUML)
  lda (mos8(PTR2)),y
  adc mos8(ESUMH)
  sta mos8(ESUMH)
  ldx mos8(T)
  dex
  rts

; after unmaking such a move
back_queened:              ; a queen is back
  lda #KING_SETS
  sta any_queen
  bne back_king           ; always
back_queen:
  jsr queens
back_king:
  WHICH
  cmp mos8(king_bank)
  beq 1f
  MAPBANK
1:
  rts

; ---- the key ----

; the key for the last move made, and its entry of rep_lo and rep_hi. The key before it goes to u_key:
; the caller takes it back from there (key_back) when it unmakes the move.
  .globl hash_move6502
hash_move6502:
  ldx mos8(usp)
  dex
  lda mos8(key)
  sta u_key0,x
  lda mos8(key+1)
  sta u_key1,x
  lda mos8(key+2)
  sta u_key2,x
  lda u_from,x
  sta mos8(FROM)
  lda u_to,x
  sta mos8(TO)
  lda u_flag,x
  sta mos8(FL)
  lda u_cap,x
  sta mos8(CAP)
  ldy mos8(castle)
  lda mos8(FL)
  bpl 1f
  ldy u_castle,x
1:
  sty mos8(LINES)
  ldy #NOSQ
  and #OLD_EP
  beq 1f
  ldy u_ep,x
1:
  sty mos8(T)
  lda mos8(FL)
  and #7
  beq 1f
  jsr hash_promotion
1:
  ldx mos8(TO)
  lda board,x
  PAGE zob_pages
  ldy mos8(TO)
  lda (mos8(PTR)),y
  ldy mos8(FROM)
  eor (mos8(PTR)),y
  eor zob_side
  eor mos8(key)
  sta mos8(key)
  lda (mos8(PTR2)),y
  ldy mos8(TO)
  eor (mos8(PTR2)),y
  eor zob_side+1
  eor mos8(key+1)
  sta mos8(key+1)
  tya
  ora #0x80
  tay
  lda (mos8(PTR)),y
  eor mos8(key+2)
  eor zob_side+2
  sta mos8(key+2)
  lda mos8(FROM)
  ora #0x80
  tay
  lda (mos8(PTR)),y
  eor mos8(key+2)
  sta mos8(key+2)
  lda mos8(CAP)
  beq 2f
  jsr hash_capture
2:
  lda mos8(LINES)         ; the castling rights before
  cmp mos8(castle)
  beq 3f
  jsr hash_castle
  lda mos8(castle)
  jsr hash_castle
3:
  lda mos8(T)             ; the en passant square before
  bmi 4f
  jsr hash_ep
4:
  lda mos8(FL)
  beq 5f
  jsr hash_special
5:
  ldy mos8(hply)          ; under MAX_REP
  lda mos8(key)
  sta rep_lo,y
  lda mos8(key+1)
  sta rep_hi,y
  rts
hash_promotion:           ; a pawn left FROM, not the piece that is on TO now
  ldx mos8(TO)
  lda board,x
  pha
  ldy mos8(FROM)
  sty mos8(SQ)
  jsr hash_piece
  pla
  and #8
  ora #1
  jmp hash_piece
hash_capture:
  ldx mos8(TO)
  lda mos8(FL)
  and #F_EP
  beq 1f
  lda #16                 ; the side has changed: White to move means Black took
  ldy mos8(side)
  beq 2f
  lda #0xf0
2:
  clc
  adc mos8(TO)
  tax
1:
  stx mos8(SQ)
  lda mos8(CAP)
  jmp hash_piece
hash_special:
  lda mos8(ep)
  bmi 1f
hash_ep:                  ; en passant square A
  and #7
  asl
  asl
  tay
  XORKEYTAB zob_ep
  rts
1:
  lda mos8(FL)
  and #F_CASTLE
  beq 2f
  jsr rook_squares
  stx mos8(SQ)
  sty mos8(T)
  lda board,y
  pha
  jsr hash_piece
  lda mos8(T)
  sta mos8(SQ)
  pla
  jmp hash_piece
2:
  rts
hash_castle:              ; rights A
  asl
  asl
  tay
  XORKEYTAB zob_castle
  rts

  .globl key_back
key_back:                 ; after undo_main, if the move had been hashed
  ldx mos8(usp)
  lda u_key0,x
  sta mos8(key)
  lda u_key1,x
  sta mos8(key+1)
  lda u_key2,x
  sta mos8(key+2)
  rts

; ---- for the C code ----

; u8 make_checked(u8 from, u8 to, u8 flag, u8 chk): try_main with the key
  .globl make_checked
make_checked:
  ldy __rc3
  sty mos8(CHK)
  sta mos8(FROM)
  stx mos8(TO)
  jsr try_main
  tax
  beq load_totals
  jsr hash_move6502
  lda #1
  rts

  .globl unmake_move
unmake_move:
  jsr undo_main
  jsr key_back
; mg and eg of the position again, which are lost when moves made from it are unmade. The search
; needs them right after making a move only, but to search a position twice. A stays.
  .globl load_totals
load_totals:
  ldx mos8(usp)
  ldy u_mg0,x
  sty mos8(mg)
  ldy u_mg1,x
  sty mos8(mg+1)
  ldy u_eg0,x
  sty mos8(eg)
  ldy u_eg1,x
  sty mos8(eg+1)
  rts

  .globl keep_totals
keep_totals:              ; void keep_totals(void)
  ldx mos8(usp)
  jmp store_totals
