; Move generation for the NES engine in 6502 assembly (llvm-mos), and picking the next move from
; the list. The C twins in engine.c make the same moves in the same order, with the same scores,
; so searches are identical node for node.
;
; Moves are 4 bytes (from, to, flag, score) written at mtop, a zero-page pointer, which is
; advanced; the caller makes sure there is room. Uses only the caller-saved __rc2..__rc19.

FROM    = __rc6
SC      = __rc7     ; ordering score written with the move

OFF      = 0xff      ; board[] value off the board (engine.h OFFBOARD)
F_DOUBLE = 0x10
F_EP     = 0x20
QUEEN    = 5
KING     = 6

; append (FROM, X, A, SC) at mtop; keeps X
.macro ADDMOVE
  ldy #2
  sta (mtop),y
  lda mos8(SC)
  iny
  sta (mtop),y
  ldy #2
  lda (mtop),y
  txa
  dey
  sta (mtop),y
  lda mos8(FROM)
  dey
  sta (mtop),y
  lda mos8(mtop)
  clc
  adc #4
  sta mos8(mtop)
  bcc 1f
  inc mos8(mtop+1)
1:
.endm

; ---- void gen_quiets(void): all but captures, queen promotions and castling ----
; Each move gets its ordering score at once: its history, or one of spec_sc if it is one of the
; moves spec_from/to/flag (killers and the hash move); underpromotions get 0. In bank 1, so the
; caller maps it. The rays read the guard bytes below the board (eval6502.s).
; Y runs along the moves of one piece (at most 27), and mtop follows after each piece.
QIDX   = __rc2     ; next entry of plist, and the end
QEND   = __rc3
QLEN   = __rc4     ; bytes written for the piece
; its row of the history, indexed by to-square
H_PAWN   = hist
H_KNIGHT = hist+8
H_BISHOP = hist+128
H_ROOK   = hist+136
H_QUEEN  = hist+256
H_KING   = hist+264

  .section .prg_rom_1.gen,"ax",@progbits
spec_sc: .byte 189, 190, 255

.macro PUTQ
  sta (mos8(mtop)),y
  iny
.endm

; append (FROM, X, \flag) with its history score; keeps X and the carry
.macro ADDQ flag, row
  lda mos8(FROM)
  PUTQ
  txa
  PUTQ
  lda #\flag
  PUTQ
  lda \row,x
  PUTQ
.endm

; the move to board+\d (\at) if that is empty; X = FROM before and after
.macro HOPQ at, d, row
  lda \at,x
  bne .Lno\@
  txa
  clc
  adc #\d
  tax
  ADDQ 0, \row
  ldx mos8(FROM)
.Lno\@:
.endm

; the empty squares along a ray of \d squares a step (downwards if \down); X = FROM before and
; after. The carry stays as it is: adding a step up never sets it, and one down always does.
.macro RAYQ d, down, row
.if \down
  lda board - \d,x
  bne .Lno\@
  sec
.else
  lda board + \d,x
  bne .Lno\@
  clc
.endif
  txa
.Lon\@:
.if \down
  adc #255 - \d
  tax
  ADDQ 0, \row
  lda board - \d,x
.else
  adc #\d
  tax
  ADDQ 0, \row
  lda board + \d,x
.endif
  bne .Lend\@
  txa
  jmp .Lon\@
.Lend\@:
  ldx mos8(FROM)
.Lno\@:
.endm

.macro DIAGQ row
  RAYQ 17, 0, \row
  RAYQ 15, 0, \row
  RAYQ 17, 1, \row
  RAYQ 15, 1, \row
.endm
.macro LINEQ row
  RAYQ 16, 0, \row
  RAYQ 16, 1, \row
  RAYQ 1, 0, \row
  RAYQ 1, 1, \row
.endm

; the pawn on X, of the side \black; \at is the square ahead
.macro PAWNQ black, at, fwd
.if \black
  cpx #0x20
  bcc .Lpromo\@
.else
  cpx #0x60
  bcs .Lpromo\@
.endif
  lda \at,x
  bne .Lout\@
  txa
  clc
  adc #\fwd
  tax
  ADDQ 0, H_PAWN
.if \black
  cpx #0x50
  bcc .Lout\@
.else
  cpx #0x30
  bcs .Lout\@
.endif
  lda \at,x
  bne .Lout\@
  txa
  clc
  adc #\fwd
  tax
  ADDQ F_DOUBLE, H_PAWN
.Lout\@:
  jmp q_done
.Lpromo\@:                ; to the last rank: captures left, right, then the push
  txa
  clc
  adc #\fwd - 1
  tax
  jsr .Lside\@
  inx
  inx
  jsr .Lside\@
  dex
  lda board,x
  bne .Lout\@
  jsr underpromotions
  jmp q_done
.Lside\@:
  lda board,x
  beq .Lnone\@
  cmp #OFF
  beq .Lnone\@
  cmp #8
.if \black
  bcs .Lnone\@
.else
  bcc .Lnone\@
.endif
  jmp underpromotions
.Lnone\@:
  rts
.endm

q_special:
  sty mos8(QLEN)
  ldx #0
1:
  lda spec_from,x
  cmp mos8(FROM)
  bne 4f
  ldy #1
2:
  lda (mos8(mtop)),y
  cmp spec_to,x
  bne 3f
  iny
  lda (mos8(mtop)),y
  cmp spec_flag,x
  beq 5f
  dey
3:
  iny
  iny
  iny
  iny
  cpy mos8(QLEN)
  bcc 2b
  bcs 4f                  ; always
5:
  iny
  lda spec_sc,x
  sta (mos8(mtop)),y
4:
  inx
  cpx #3
  bne 1b
  ldy mos8(QLEN)
  jmp q_next

  .globl gen_quiets
gen_quiets:
  ldx mos8(side)
  txa
  asl
  asl
  asl
  asl
  sta mos8(QIDX)
  clc
  adc mos8(pcount),x
  sta mos8(QEND)
  jmp q_piece
q_done:                   ; Y = the bytes written
  tya
  beq q_piece
  lda mos8(FROM)          ; does one of the special moves start here?
  cmp spec_from
  beq q_special
  cmp spec_from+1
  beq q_special
  cmp spec_from+2
  beq q_special
q_next:
  tya
  clc
  adc mos8(mtop)
  sta mos8(mtop)
  bcc q_piece
  inc mos8(mtop+1)
q_piece:
  ldx mos8(QIDX)
  cpx mos8(QEND)
  bne 1f
  rts
1:
  inc mos8(QIDX)
  ldy plist,x
  sty mos8(FROM)
  ldx mos8(FROM)
  lda board,y
  ldy #0
  and #7
  cmp #2
  bcc q_pawn
  bne 1f
  jmp q_knight
1:
  cmp #4
  bcs 1f
  jmp q_bishop
1:
  bne 1f
  jmp q_rook
1:
  cmp #KING
  bcs 1f
  jmp q_queen
1:
  jmp q_king
q_pawn:
  lda mos8(side)
  beq 1f
  jmp q_black
1:
  PAWNQ 0, board+16, 16
q_knight:
  HOPQ board+33, 33, H_KNIGHT
  HOPQ board+31, 31, H_KNIGHT
  HOPQ board+18, 18, H_KNIGHT
  HOPQ board+14, 14, H_KNIGHT
  HOPQ board-33, 0xdf, H_KNIGHT
  HOPQ board-31, 0xe1, H_KNIGHT
  HOPQ board-18, 0xee, H_KNIGHT
  HOPQ board-14, 0xf2, H_KNIGHT
  jmp q_done
q_black:
  PAWNQ 1, board-16, 0xf0
q_bishop:
  DIAGQ H_BISHOP
  jmp q_done
q_rook:
  LINEQ H_ROOK
  jmp q_done
q_queen:
  DIAGQ H_QUEEN
  LINEQ H_QUEEN
  jmp q_done
q_king:
  HOPQ board+17, 17, H_KING
  HOPQ board+15, 15, H_KING
  HOPQ board-17, 0xef, H_KING
  HOPQ board-15, 0xf1, H_KING
  HOPQ board+16, 16, H_KING
  HOPQ board-16, 0xf0, H_KING
  HOPQ board+1, 1, H_KING
  HOPQ board-1, 0xff, H_KING
  jmp q_done

underpromotions:          ; to square X (kept)
.irp f, 2, 4, 3
  lda mos8(FROM)
  PUTQ
  txa
  PUTQ
  lda #\f
  PUTQ
  lda #0
  PUTQ
.endr
  rts

; ---- void gen_captures(void): see engine.c, which has the same in C ----
; (gen_safe and gen_minv as there.) FROM and SC are ADDMOVE's. In bank 0.
;
; The C goes by victim; here each of our pieces looks for victims, as the rays cost only 6 cycles
; an empty square, and the few hits are then put in the C's order: a hit's key is the victim's
; index in its list * 4, + 3 or 2 for a pawn on the C's p1 or p2 side, and a higher key comes
; first (hits of one key stay in the order found).
OWN    = __rc2     ; index into our piece list, counting down
VTYPE  = __rc3
ATYPE  = __rc4     ; type of the piece on FROM
KEY    = __rc5
HITS   = __rc8
DIST   = __rc9
PROMO  = __rc10    ; not 0: a pawn is about to promote
SIDE8  = __rc11    ; colour bit of our pieces
MAXHITS = 54

; The move stack. On the cartridge it overlaps the harness's mailbox: 18 bytes of answers, then the
; position as text (nes_main.c), which is read before the search starts writing moves here.
  .section .prg_ram.moves,"aw",@nobits
  .globl mailbox, mv
mailbox: .fill 18
mv:      .fill 1664       ; 4 * MAX_MOVES

  .section .prg_ram.att,"aw",@nobits
hkey:  .fill MAXHITS
hfrom: .fill MAXHITS
hto:   .fill MAXHITS
hsc:   .fill MAXHITS

  .section .prg_rom_0.gen,"ax",@progbits
  .globl type_bits
type_bits: .byte 0, 2, 4, 8, 16, 32, 64
lesser:    .byte 0, 2, 4, 4, 5, 6, 7
vscore:    .byte 0, 208, 216, 224, 232, 240, 248

; a victim \d squares away? X = FROM before and after
.macro HOPC at, d, black
  lda \at,x
.if \black
  beq .Lno\@
  cmp #8
  bcs .Lno\@
.else
  bmi .Lno\@              ; off the board
  cmp #8
  bcc .Lno\@
.endif
  ldy #\d
  jsr hop_hit_\black
.Lno\@:
.endm

; a victim along a ray of \d squares a step (downwards if \down)?
.macro RAYC d, down, black
.irp n, 1, 2, 3, 4, 5, 6, 7
.if \down
  lda board - (\d) * \n,x
.else
  lda board + (\d) * \n,x
.endif
  bne .Lhit\@
.endr
  beq .Lno\@              ; always
.Lhit\@:
.if \black
  cmp #8
  bcs .Lno\@
.else
  bmi .Lno\@
  cmp #8
  bcc .Lno\@
.endif
.if \down
  ldy #256 - \d
.else
  ldy #\d
.endif
  jsr ray_hit_\black
.Lno\@:
.endm

.macro CAPTURES black, p1, p2, last
  ldx mos8(pcount + \black)
  jmp .Lnext\@
.Lpromo\@:
  sty mos8(PROMO)
.if \black                ; always, by the comparison that led here
  bcc .Lnext\@
.else
  bcs .Lnext\@
.endif
.Lpawn1\@:
.if \black == 0
  cmp #OFF
  beq .Lsecond\@
.endif
  sty mos8(FROM)
  stx mos8(OWN)
  ldx #3
  ldy #\p1
  jsr pawn_hit
  ldy mos8(FROM)
  ldx mos8(OWN)
  jmp .Lsecond\@
.Lpawn2\@:
.if \black == 0
  cmp #OFF
  beq .Lnext\@
.endif
  sty mos8(FROM)
  stx mos8(OWN)
  ldx #2
  ldy #\p2
  jsr pawn_hit
.Lpiecedone\@:
  ldx mos8(OWN)
.Lnext\@:
  dex
  bmi .Ldone\@
  ldy plist + 16 * \black,x
  lda board,y
  cmp #1 + 8 * \black
  bne .Lpiece\@
.if \black
  cpy #0x20
  bcc .Lpromo\@
  lda board - 15,y
  beq .Lsecond\@
  cmp #8
  bcc .Lpawn1\@
.Lsecond\@:
  lda board - 17,y
  beq .Lnext\@
  cmp #8
  bcs .Lnext\@
  bcc .Lpawn2\@
.else
  cpy #0x60
  bcs .Lpromo\@
  lda board + 15,y
  cmp #8
  bcs .Lpawn1\@
.Lsecond\@:
  lda board + 17,y
  cmp #8
  bcc .Lnext\@
  bcs .Lpawn2\@
.endif
.Ldone\@:
  jmp emit
.Lpiece\@:
  stx mos8(OWN)
  sty mos8(FROM)
  ldx mos8(FROM)
  and #7
  sta mos8(ATYPE)
  lsr
  bcc .Lother\@
  jmp .Ldiag\@            ; bishop or queen
.Lother\@:
  cmp #2
  bcc .Lknight\@
  bne .Lking\@
  jmp .Lline\@
.Lknight\@:
  HOPC board+33, 33, \black
  HOPC board+31, 31, \black
  HOPC board+18, 18, \black
  HOPC board+14, 14, \black
  HOPC board-33, 0xdf, \black
  HOPC board-31, 0xe1, \black
  HOPC board-18, 0xee, \black
  HOPC board-14, 0xf2, \black
  jmp .Lpiecedone\@
.Lking\@:
  HOPC board+17, 17, \black
  HOPC board+15, 15, \black
  HOPC board-17, 0xef, \black
  HOPC board-15, 0xf1, \black
  HOPC board+16, 16, \black
  HOPC board-16, 0xf0, \black
  HOPC board+1, 1, \black
  HOPC board-1, 0xff, \black
  jmp .Lpiecedone\@
.Ldiag\@:
  RAYC 17, 0, \black
  RAYC 15, 0, \black
  RAYC 17, 1, \black
  RAYC 15, 1, \black
  lda mos8(ATYPE)
  cmp #3
  bne .Lline\@
  jmp .Lpiecedone\@
.Lline\@:
  RAYC 16, 0, \black
  RAYC 16, 1, \black
  RAYC 1, 0, \black
  RAYC 1, 1, \black
  jmp .Lpiecedone\@
.endm

  .globl gen_captures
gen_captures:
  ldy #0
  sty mos8(HITS)
  sty mos8(PROMO)
  lda mos8(side)
  asl
  asl
  asl
  sta mos8(SIDE8)
  ldx mos8(gen_minv)
  cpx #KING
  bcc 1f
  jmp promotions          ; not even a queen would do
1:
  tay                     ; SIDE8
  beq 1f
  jmp captures_black
1:
  CAPTURES 0, 15, 17
captures_black:
  CAPTURES 1, 0xf1, 0xef

no_hit:
  rts
; a pawn takes the piece A (colour bit 0 or 1 as it is) Y squares on; X = the low bits of its key
pawn_hit:
  and #7
  cmp mos8(gen_minv)
  bcc no_hit
  sta mos8(VTYPE)
  stx mos8(KEY)
  tya
  clc
  adc mos8(FROM)
  tay
  lda pindex,y
  beq no_hit                  ; the king
  asl
  asl
  ora mos8(KEY)
  sta mos8(KEY)
  ldx mos8(VTYPE)
  lda vscore,x
  sbc #0                  ; - 1: carry clear
  jmp insert

; \black's piece on X = FROM (type ATYPE) runs into the enemy piece A: a ray of Y squares a step,
; or a hop of Y squares. Keeps X.
.macro HITS_OF black
ray_hit_\black:
  and #7
  cmp mos8(gen_minv)
  bcc 9f
  sta mos8(VTYPE)
  sty mos8(DIST)
  txa
1:
  clc
  adc mos8(DIST)
  tay
  lda board,y
  bne 2f
  tya
  jmp 1b
hop_hit_\black:
  and #7
  cmp mos8(gen_minv)
  bcc 9f
  sta mos8(VTYPE)
  tya
  clc
  adc mos8(FROM)
  tay
2:                        ; the victim is on Y
  lda pindex,y
  beq 9f                  ; the king
  asl
  asl
  sta mos8(KEY)
  ldx mos8(VTYPE)
  lda mos8(ATYPE)
  cmp lesser,x
  bcc 3f
.if \black                ; a dearer piece: is the victim defended by a pawn?
  lda board-15,y
  cmp #1
  beq hit_loses
  lda board-17,y
  cmp #1
  beq hit_loses
.else
  lda board+15,y
  cmp #9
  beq hit_loses
  lda board+17,y
  cmp #9
  beq hit_loses
.endif
3:
  lda vscore,x
  sec
  sbc mos8(ATYPE)
.endm
  HITS_OF 1
  jmp insert
hit_loses:                ; left out, or for later
  lda mos8(gen_safe)
  bne 9f
  lda vscore,x
  sec
  sbc #192
  sbc mos8(ATYPE)
  jmp insert
9:
  ldx mos8(FROM)
  rts
  HITS_OF 0

insert:                   ; the hit FROM, Y, KEY, score A: after those with as high a key
  sta mos8(SC)
  ldx mos8(HITS)
  beq 5f
  cpx #MAXHITS
  bcc 4f
9:
  ldx mos8(FROM)
  rts
4:
  lda hkey-1,x
  cmp mos8(KEY)
  bcs 5f
  sta hkey,x
  lda hfrom-1,x
  sta hfrom,x
  lda hto-1,x
  sta hto,x
  lda hsc-1,x
  sta hsc,x
  dex
  bne 4b
5:
  lda mos8(KEY)
  sta hkey,x
  lda mos8(FROM)
  sta hfrom,x
  tya
  sta hto,x
  lda mos8(SC)
  sta hsc,x
  inc mos8(HITS)
  ldx mos8(FROM)
  rts

  .section .text.captures,"ax",@progbits
; write the hits, in order, as moves
emit:
  ldy #0
  ldx mos8(HITS)
  beq 3f
  ldx #0
1:
  lda hfrom,x
  sta (mtop),y
  iny
  lda hto,x
  sta (mtop),y
  iny
  lda #0
  sta (mtop),y
  iny
  lda hsc,x
  sta (mtop),y
  iny
  inx
  cpx mos8(HITS)
  bne 1b
  tya
  clc
  adc mos8(mtop)
  sta mos8(mtop)
  bcc 3f
  inc mos8(mtop+1)
3:                        ; en passant, then queen promotions
  lda mos8(ep)
  bmi 4f
  jsr take_ep
4:
  lda mos8(PROMO)
  beq 5f
  jmp promotions
5:
  rts

take_ep:                  ; to square A
  ldx mos8(gen_minv)
  cpx #2
  bcs 3f
  tax
  lda #207
  sta mos8(SC)
  lda mos8(side)
  asl
  sta mos8(KEY)
1:
  ldy mos8(KEY)
  txa
  clc
  adc ep_from,y
  tay
  lda board,y
  eor mos8(SIDE8)
  cmp #1
  bne 2f
  sty mos8(FROM)
  lda #F_EP
  jsr add_move
2:
  inc mos8(KEY)
  lda mos8(KEY)
  lsr
  bcs 1b
3:
  rts
ep_from: .byte 0xf1, 0xef, 15, 17

promotions:
  ldx #0x67
  ldy #16
  lda mos8(side)
  beq 1f
  ldx #0x17
  ldy #0xf0
1:
  sty mos8(DIST)
2:
  lda board,x
  eor mos8(SIDE8)
  cmp #1
  beq promote
3:
  dex
  txa
  and #8
  beq 2b
  rts
promote:
  stx mos8(FROM)
  txa
  clc
  adc mos8(DIST)
  tax
  lda board,x
  bne 4f
  lda #195
  sta mos8(SC)
  lda #QUEEN
  jsr add_move
4:
  lda mos8(SIDE8)         ; the C's order: fifteen squares on first
  bne 5f
  dex
  jsr promo_takes
  inx
  inx
  jsr promo_takes
  ldx mos8(FROM)
  bne 3b                  ; always
5:
  inx
  jsr promo_takes
  dex
  dex
  jsr promo_takes
  ldx mos8(FROM)
  bne 3b                  ; always
promo_takes:              ; on X, if an enemy piece is there (keeps X)
  lda board,x
  beq 6f
  bmi 6f
  eor mos8(SIDE8)
  cmp #8
  bcc 6f
  and #7
  tay
  lda vscore,y
  sec
  sbc #1
  sta mos8(SC)
  lda #QUEEN
add_move:
  ADDMOVE
6:
  rts

; ---- void pick(Move *p, u8 n): swap the best-scored of the n moves from p on into p ----
; p in __rc2/3 (kept), n in A (at least 1). Of equals the first counts, so going down from the
; last one an equal score is taken too; the steps are written out for the last 32 to look at.
FIRST = __rc2
SCAN  = __rc4
BEST  = __rc6
TOP   = __rc8
BESTY = __rc9      ; the best one so far: offset of its score from FIRST
STEPS = 32
  .section .rodata.pick,"a",@progbits
pick_from:                ; where to start for n moves, less 2
.irp n, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31
  .2byte pick_steps + 12 * (STEPS - 1 - \n)
.endr

  .section .text.pick,"ax",@progbits
pick_one:
  rts
  .globl pick
pick:
  sec
  sbc #1
  beq pick_one
  cmp #64
  bcc 1f
  jmp pick_many
1:
  tax                     ; the last one
  asl
  asl
  ora #3
  tay
  sty mos8(BESTY)
  lda (mos8(FIRST)),y
  sta mos8(TOP)
  cpx #STEPS + 1
  bcs pick_down
pick_go:
  txa
  asl
  tax
  lda pick_from-2,x
  sta mos8(SCAN)
  lda pick_from-1,x
  sta mos8(SCAN+1)
  jmp (SCAN)
1:
  sta mos8(TOP)
  sty mos8(BESTY)
pick_down:                ; more than STEPS below: one at a time; X = how many
  dey
  dey
  dey
  dey
  lda (mos8(FIRST)),y
  dex
  cmp mos8(TOP)
  bcs 2f
  cpx #STEPS + 1
  bcs pick_down
  bcc pick_go             ; always
2:
  cpx #STEPS + 1
  bcs 1b
  sta mos8(TOP)
  sty mos8(BESTY)
  bcc pick_go             ; always
pick_steps:
.irp n, 31, 30, 29, 28, 27, 26, 25, 24, 23, 22, 21, 20, 19, 18, 17, 16, 15, 14, 13, 12, 11, 10, 9, 8, 7, 6, 5, 4, 3, 2, 1, 0
  ldy #4 * \n + 3
  lda (mos8(FIRST)),y
  cmp mos8(TOP)
  bcc .Lno\@\n
  sta mos8(TOP)
  sty mos8(BESTY)
.Lno\@\n:
.endr
  lda mos8(BESTY)
  sec
  sbc #3
  bne 1f
  rts
1:
  clc
  adc mos8(FIRST)
  sta mos8(BEST)
  lda mos8(FIRST+1)
  adc #0
  sta mos8(BEST+1)
pick_swap:
.irp n, 3, 2, 1, 0
  ldy #\n
  lda (mos8(FIRST)),y
  tax
  lda (mos8(BEST)),y
  sta (mos8(FIRST)),y
  txa
  sta (mos8(BEST)),y
.endr
  rts

pick_many:                ; more than 64: up from the first, with a pointer
  tax
  lda mos8(FIRST)
  sta mos8(SCAN)
  sta mos8(BEST)
  lda mos8(FIRST+1)
  sta mos8(SCAN+1)
  sta mos8(BEST+1)
  ldy #3
  lda (mos8(SCAN)),y
  sta mos8(TOP)
1:
  lda mos8(SCAN)
  clc
  adc #4
  sta mos8(SCAN)
  bcc 2f
  inc mos8(SCAN+1)
2:
  lda (mos8(SCAN)),y
  cmp mos8(TOP)
  bcc 3f
  beq 3f
  sta mos8(TOP)
  lda mos8(SCAN)
  sta mos8(BEST)
  lda mos8(SCAN+1)
  sta mos8(BEST+1)
3:
  dex
  bne 1b
  jmp pick_swap           ; perhaps with itself
