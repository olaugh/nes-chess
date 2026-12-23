; The main search's recursion and move loop for the NES engine in 6502 assembly (llvm-mos). The
; C twin is node(), try_null() and search_moves() in engine.c (host build): the same moves in the
; same order, with node_head, tt_find, tt_cut and tt_store there. What is seldom run is still C,
; which is never re-entered: a level's variables are in the s_ tables by ply, and it takes two
; bytes of the hardware stack and nothing else.

MAX_PLY  = 24       ; engine.h
F_EP     = 0x20
KING     = 6
LMR_A    = 2        ; t_LmrA, B, C (engine.c checks these)
LMR_B    = 7
LMR_C    = 42
MV_LAST  = 1664     ; 4 * MAX_MOVES
LOSING   = 100      ; scores below: captures that lose material
KILLER   = 189      ; the least score of a killer
ROOM     = 768      ; 4 * (MAX_MOVES - GEN_ROOM)
QUEEN    = 5
F_DOUBLE = 0x10
F_CASTLE = 0x40
SURE     = 29900    ; MATE - 100: scores beyond are mates
PLIES    = MAX_PLY + 1
; the pages of a hash table (Hash in engine.c, which checks these) and the bits of its db
T_LOCK   = 0
T_FROM   = 256
T_TO     = 512
T_DB     = 768
T_SCORE0 = 1024
T_SCORE1 = 1280
T_CORR   = 1536
LOCK_SQ  = 0x88
TT_DEPTH = 15
TT_AGE   = 0x10
TT_LOCK  = 0x20
EXACT    = 0x40     ; the bound: exact, a lower one, an upper one
LOWER    = 0x80
UPPER    = 0xC0

P     = __rc2       ; the current move, where pick wants it
FL    = __rc2       ; and then its parts, where try_main does
FROM  = __rc3
TO    = __rc4
CHK   = __rc7
CNT   = __rc6
; node_head and tt_store
SC    = __rc2       ; a score (2 bytes)
DB    = __rc4       ; the entry's db; the depth to store
LOCK2 = __rc5       ; the key's third byte
LOCK3 = __rc6       ; the same * 2
SECOND = __rc7      ; which table
PV    = __rc7       ; an open window
CORR  = __rc8       ; 2 bytes

  .section .prg_ram.search,"aw",@nobits
s_alo:   .fill MAX_PLY
s_ahi:   .fill MAX_PLY
s_blo:   .fill MAX_PLY
s_bhi:   .fill MAX_PLY
s_elo:   .fill MAX_PLY  ; static score
s_ehi:   .fill MAX_PLY
s_depth: .fill MAX_PLY
s_check: .fill MAX_PLY
s_maxq:  .fill MAX_PLY  ; quiet moves to try once there is a legal move
s_tfrom: .fill MAX_PLY  ; the hash move; s_tfrom = NOSQ if there is none to play
s_tto:   .fill MAX_PLY
s_tflag: .fill MAX_PLY
s_plo:   .fill MAX_PLY  ; the current move
s_phi:   .fill MAX_PLY
s_mlo:   .fill MAX_PLY  ; mtop to restore
s_mhi:   .fill MAX_PLY
s_blow:  .fill MAX_PLY  ; the best score, and its move
s_bhigh: .fill MAX_PLY
s_bplo:  .fill MAX_PLY
s_bphi:  .fill MAX_PLY
s_raise: .fill MAX_PLY  ; alpha was raised
s_legal: .fill MAX_PLY
s_quiets: .fill MAX_PLY
s_quiet: .fill MAX_PLY  ; the current move is quiet
s_stage: .fill MAX_PLY  ; 0 hash move, 1 captures, 2 quiet moves
s_left:  .fill MAX_PLY  ; moves left in the stage
s_picks: .fill MAX_PLY  ; how many of them to put in order still
s_hashed: .fill MAX_PLY ; the key has been worked out for the move made
s_step:  .fill MAX_PLY  ; 0 reduced, 1 null window, 2 full window
nh_open: .fill 1        ; not 0: an open window or in check, so no pruning
nh_corr: .fill 1        ; the correction in the hash table, a quarter of it
ts_bound: .fill 1       ; tt_store's bound

  .section .text.search,"ax",@progbits

; is the position in \table (Y = the key's low byte)? X = its db; or on to \no
.macro TTFIND table, no
  lda mos8(key+1)
  cmp \table + T_LOCK,y
  bne \no
  lda \table + T_FROM,y
  eor mos8(LOCK2)
  and #LOCK_SQ
  bne \no
  lda \table + T_TO,y
  eor mos8(LOCK3)
  and #LOCK_SQ
  bne \no
  lda \table + T_DB,y
  tax
  eor mos8(LOCK2)
  and #TT_LOCK
  bne \no
.endm
.macro TTLOAD table
  lda \table + T_FROM,y
  and #0xff - LOCK_SQ
  sta mos8(nm_ttm)
  lda \table + T_TO,y
  and #0xff - LOCK_SQ
  sta mos8(nm_ttm+1)
  lda \table + T_SCORE0,y
  sta mos8(SC)
  lda \table + T_SCORE1,y
  sta mos8(SC+1)
  lda \table + T_CORR,y
.endm
.macro COUNTMAIN
.ifdef STATS
  inc n_main
  bne .Lc\@
  inc n_main+1
  bne .Lc\@
  inc n_main+2
.Lc\@:
.endif
.endm

; the null move: Y = the ply, the node's variables saved
sm_null:
  jsr make_null
  ldy mos8(s_ply)
  lda #1                  ; it keeps the key itself
  sta s_hashed,y
  ldx s_depth,y           ; depth - 3, or - 4 from 7 on
  dex
  dex
  dex
  cpx #4                  ; depth > 6
  bcc 1f
  dex
1:
  stx mos8(nm_depth)
  sec                     ; window -beta, -beta + 1
  lda #0
  sbc s_blo,y
  sta mos8(nm_alpha)
  lda #0
  sbc s_bhi,y
  sta mos8(nm_alpha+1)
  lda mos8(nm_alpha)
  clc
  adc #1
  sta mos8(nm_beta)
  lda mos8(nm_alpha+1)
  adc #0
  sta mos8(nm_beta+1)
  lda #0
  sta mos8(nm_null)
  inc mos8(s_ply)
  jsr node6502
  dec mos8(s_ply)
  sta mos8(nm_eval)       ; the score, negated: null_cut's argument
  stx mos8(nm_eval+1)
  jsr unmake_null
  ldy mos8(s_ply)
  sty mos8(nm_ply)
  lda s_blo,y
  sta mos8(nm_beta)
  lda s_bhi,y
  sta mos8(nm_beta+1)
  jsr null_cut            ; 1: cut off, with the score in nm_eval
  tax
  bne sm_result
  ldy mos8(s_ply)
  lda s_tfrom,y           ; pseudo_legal wants it back
  sta mos8(nm_ttm)
  lda s_tto,y
  sta mos8(nm_ttm+1)
  lda s_tflag,y
  sta mos8(nm_ttm+2)
  jmp sm_moves
sm_result:
  lda mos8(nm_eval)
  ldx mos8(nm_eval+1)
  rts

node_root:
  jsr load_totals
  lda plist
  ldx mos8(side)
  beq 1f
  lda plist+16
1:
  pha
  txa
  eor #1
  tax
  pla
  jsr attacked
  sta mos8(nm_check)
  clc
  adc mos8(nm_depth)
  sta mos8(nm_depth)
  jmp node_inner
node_hash:                ; the key after the move that led here (Y = the ply, kept)
  lda #1
  sta s_hashed-1,y
  jsr hash_move6502
  ldy mos8(s_ply)
  rts
node_back:                ; at least 3 reversible moves (A) led here
  ldx mos8(nm_beta+1)     ; is a draw enough?
  bmi 1f
  bne 3f
  ldx mos8(nm_beta)
  bne 3f
1:                        ; can we take back our last move, the other side having taken back its own?
  cpy #3
  bcc 3f
  ldx mos8(usp)
  lda u_to-1,x
  cmp u_from-3,x
  bne 2f
  lda u_from-1,x
  cmp u_to-3,x
  bne 2f
  lda u_flag-3,x          ; castling rights lost or an en passant square before?
  ora u_flag-2,x
  ora u_flag-1,x
  bne 2f
  sta mos8(nm_ttm+2)
  lda u_to-2,x
  sta mos8(nm_ttm)
  lda u_from-2,x
  sta mos8(nm_ttm+1)
  jsr ttm_ok
  tax
  bne node_draw
  ldy mos8(s_ply)
2:
  lda mos8(halfmove)
3:
  cmp #4                  ; the fewest plies back to the same position
  bcc node_new
  cmp #100
  bcs node_draw
  lda s_hashed-1,y
  bne 1f
  jsr node_hash
1:
  lda mos8(hply)          ; the first position to compare with, + 2: hply - halfmove, or 0
  sec
  sbc mos8(halfmove)
  bcs 2f
  lda #0
  sec
2:
  adc #1                  ; and the carry
  sta mos8(CNT)
  lda mos8(hply)
  sec
  sbc #4
  bcc node_new
  tax
3:
  lda rep_lo,x
  cmp mos8(key)
  beq 5f
4:
  cpx mos8(CNT)
  bcc node_new
  dex
  dex
  jmp 3b
5:
  lda rep_hi,x
  cmp mos8(key+1)
  bne 4b
node_draw:
  lda #0
  tax
  rts
node_leaf:
  sty mos8(ev_ply)
  lda mos8(nm_alpha)
  sta mos8(ev_alpha)
  lda mos8(nm_alpha+1)
  sta mos8(ev_alpha+1)
  lda mos8(nm_beta)
  sta mos8(ev_beta)
  lda mos8(nm_beta+1)
  sta mos8(ev_beta+1)
  lda mos8(search_stop)   ; (searched again after the time ran out)
  bne 1f
  jmp qsearch6502         ; which counts the node
1:
  inc mos8(nodes)
  bne node_draw
  inc mos8(nodes+1)
  jmp node_draw
node_root_j:
  jmp node_root
node_done:
  lda mos8(nm_eval)
  ldx mos8(nm_eval+1)
  rts

; ---- s16 node6502(void): the score of the node nm_alpha, nm_beta, nm_depth, nm_null, s_ply ----
  .globl node6502
node6502:
  ldy mos8(s_ply)
  beq node_root_j
  lda mos8(halfmove)
  cmp #3
  bcc node_new
  jmp node_back
node_new:                 ; no repetition; Y = the ply
  ldx mos8(usp)
  lda u_check-1,x
  sta mos8(nm_check)
  beq 1f
  inc mos8(nm_depth)
1:
  lda mos8(nm_depth)
  beq node_leaf
  bmi node_leaf
  lda s_hashed-1,y
  bne node_inner
  jsr node_hash
  jmp node_inner
nh_zero:
  lda #0
  tax
  rts
nh_static:                ; no deeper than this: the estimate
  lda #0
nh_window:                ; eval_window with ev_full = A
  sta mos8(ev_full)
  lda mos8(s_ply)
  sta mos8(ev_ply)
  jmp eval_window

; ---- node_head: what settles the node before any move is made ----
node_inner:
  inc mos8(nodes)
  bne 1f
  inc mos8(nodes+1)
  bne 1f
  inc mos8(nodes+2)
1:
  lda mos8(nodes)
  and time_mask
  bne 1f
  lda #0
  jsr time_up
  tax
  beq 1f
  lda #1
  sta mos8(search_stop)
1:
  lda mos8(search_stop)
  bne nh_zero
  lda mos8(s_ply)
  cmp #MAX_PLY - 1
  bcs nh_static
  tsx
  cpx #58                 ; stack_low(), 56 in a routine called from here
  bcc nh_static
  ldy #1                  ; an open window, unless beta is alpha + 1
  ldx mos8(nm_alpha)
  inx
  cpx mos8(nm_beta)
  bne 1f
  lda mos8(nm_beta+1)
  cpx #1                  ; carry clear: alpha + 1 carries
  sbc mos8(nm_alpha+1)
  bne 1f
  dey
1:
  sty mos8(PV)
  tya
  ora mos8(nm_check)
  sta nh_open

  ldy mos8(key)
  lda mos8(key+2)
  sta mos8(LOCK2)
  asl
  sta mos8(LOCK3)
  TTFIND tt0, 1f
  TTLOAD tt0
  jmp nh_hit
1:
  TTFIND tt1, 1f
  TTLOAD tt1
  jmp nh_hit
1:
  lda #0
  sta mos8(nm_ttm)
  sta mos8(nm_ttm+1)
  sta mos8(nm_ttm+2)
  COUNTMAIN
nh_fresh:
  ldx nh_open
  bne 2f
  ldx mos8(nm_depth)      ; an estimate will do if it settles the tests below and futility
  cpx #5
  bcc 1f
  ldx #5
1:
  sec
  lda mos8(nm_alpha)
  sbc below_lo,x
  sta mos8(ev_alpha)
  lda mos8(nm_alpha+1)
  sbc below_hi,x
  sta mos8(ev_alpha+1)
  clc
  lda mos8(nm_beta)
  adc above_lo,x
  sta mos8(ev_beta)
  lda mos8(nm_beta+1)
  adc above_hi,x
  sta mos8(ev_beta+1)
  jmp 3f
2:
  lda any_score
  sta mos8(ev_alpha)
  lda any_score+1
  sta mos8(ev_alpha+1)
  lda any_score+2
  sta mos8(ev_beta)
  lda any_score+3
  sta mos8(ev_beta+1)
3:
  lda #1
  jsr nh_window
  sta mos8(nm_eval)
  stx mos8(nm_eval+1)
  jmp nh_prune

nh_mate:
  lda #0
  jsr mate_ply
  jmp nh_cut
nh_done_j:
  jmp nh_done
nh_hit:                   ; X = its db, A = its correction
  sta nh_corr
  stx mos8(DB)
  ldy mos8(s_ply)
  beq nh_known_j
  lda mos8(PV)            ; does its score settle the node? Not with an open window
  bne nh_known_j
  txa
  and #TT_DEPTH
  tax
  sec
  sbc mos8(nm_depth)
  bmi nh_shallow
  lda mos8(SC+1)          ; a mate's score? Quickly no
  clc
  adc #mos16hi(SURE)
  cmp #2 * mos16hi(SURE)
  bcs nh_mate
nh_cut:
  bit mos8(DB)
  bpl nh_done_j           ; exact
  bvs 2f
  lda mos8(SC)            ; at least this: beta?
  cmp mos8(nm_beta)
  lda mos8(SC+1)
  sbc mos8(nm_beta+1)
  bvc 1f
  eor #0x80
1:
  bpl nh_done_j
  bmi nh_known            ; always
2:
  lda mos8(nm_alpha)      ; at most this: alpha?
  cmp mos8(SC)
  lda mos8(nm_alpha+1)
  sbc mos8(SC+1)
  bvc 1f
  eor #0x80
1:
  bpl nh_done_j
nh_known_j:
  jmp nh_known
nh_shallow:               ; a score from one ply less is good enough if it is well outside the window
  cmp #0xff
  bne nh_known
  txa
  beq nh_known
  lda mos8(nm_check)
  bne nh_known
  lda mos8(SC)            ; between -5000 and 5000?
  clc
  adc #mos16lo(4999)
  tax
  lda mos8(SC+1)
  adc #mos16hi(4999)
  cpx #mos16lo(9999)
  sbc #mos16hi(9999)
  bcs nh_known
  bit mos8(DB)
  bpl 2f
  bvs 4f
2:
  sec
  lda mos8(SC)
  sbc tc_margin
  tay
  lda mos8(SC+1)
  sbc tc_margin+1
  tax
  cpy mos8(nm_beta)
  sbc mos8(nm_beta+1)
  bvc 3f
  eor #0x80
3:
  bmi 3f
  tya
  rts
3:
  bit mos8(DB)
  bmi nh_known            ; a lower bound (an upper one went to 4)
4:
  clc
  lda mos8(SC)
  adc tc_margin
  tay
  lda mos8(SC+1)
  adc tc_margin+1
  tax
  cpy mos8(nm_beta)       ; at most alpha = less than beta here
  sbc mos8(nm_beta+1)
  bvc 5f
  eor #0x80
5:
  bpl nh_known
  tya
  rts

nh_known:                 ; the hash move's flag
  COUNTMAIN
  ldx mos8(nm_ttm)
  lda board,x
  and #7
  tay
  ldx #0
  lda mos8(nm_ttm+1)
  cpy #1
  bne 1f
  eor mos8(nm_ttm)
  ldx #F_DOUBLE           ; ranks 2 to 4, 7 to 5
  cmp #0x20
  beq 2f
  lda mos8(nm_ttm+1)
  ldx #F_EP
  cmp mos8(ep)
  beq 2f
  ldx #QUEEN              ; others are not stored
  cmp #8
  bcc 2f
  cmp #0x70
  bcs 2f
  ldx #0
  beq 2f                  ; always
1:
  cpy #KING
  bne 2f
  eor mos8(nm_ttm)        ; e to g, c: 4 ^ 6, 4 ^ 2
  cmp #2
  beq 3f
  cmp #6
  bne 2f
3:
  ldx #F_CASTLE
2:
  stx mos8(nm_ttm+2)
  lda mos8(s_ply)
  bne 1f
  jmp nh_fresh
1:                        ; the estimate, with the correction worked out when this position was stored
  lda #0
  jsr nh_window
  sta mos8(SC)
  stx mos8(SC+1)
  ldx #0
  lda nh_corr
  bpl 1f
  dex
1:
  stx mos8(CORR+1)
  asl
  rol mos8(CORR+1)
  asl
  rol mos8(CORR+1)
  sta mos8(CORR)
  ldy mos8(s_ply)
  sta corr+1,y
  sec                     ; more than the estimate's, White's view
  sbc corr,y
  tax
  lda mos8(CORR+1)
  sta corr+PLIES+1,y
  sbc corr+PLIES,y
  sta mos8(CORR+1)
  lda mos8(side)
  bne 1f
  clc
  txa
  adc mos8(SC)
  sta mos8(nm_eval)
  lda mos8(CORR+1)
  adc mos8(SC+1)
  jmp 2f
1:
  stx mos8(CORR)
  sec
  lda mos8(SC)
  sbc mos8(CORR)
  sta mos8(nm_eval)
  lda mos8(SC+1)
  sbc mos8(CORR+1)
2:
  sta mos8(nm_eval+1)

nh_prune:
  ldy #255                ; how many quiet moves to try
  ldx nh_open
  bne nh_search
  ldx mos8(nm_depth)
  cpx #5
  bcs nh_search
  sec                     ; so far above beta that it will stay there?
  lda mos8(nm_eval)
  sbc rfp_lo,x
  tay
  lda mos8(nm_eval+1)
  sbc rfp_hi,x
  cpy mos8(nm_beta)
  sbc mos8(nm_beta+1)
  bvc 1f
  eor #0x80
1:
  bmi 2f
  jmp node_done
nh_done:
  lda mos8(SC)
  ldx mos8(SC+1)
  rts
2:
  ldy #255
  cpx #4
  bcs nh_search
  ldy lmp_count,x         ; late-move pruning, or none by futility
  cpx #3
  bcs nh_search
  sty mos8(nm_maxq)
  clc
  lda mos8(nm_eval)
  adc fut_lo,x
  tay
  lda mos8(nm_eval+1)
  adc fut_hi,x
  cpy mos8(nm_beta)       ; at most alpha = less than beta here
  sbc mos8(nm_beta+1)
  bvc 1f
  eor #0x80
1:
  ldy mos8(nm_maxq)
  cmp #0x80
  bcc nh_search
  ldy #0
nh_search:
  sty mos8(nm_maxq)
  ldy mos8(s_ply)
  lda mos8(nm_alpha)
  sta s_alo,y
  lda mos8(nm_alpha+1)
  sta s_ahi,y
  lda mos8(nm_beta)
  sta s_blo,y
  lda mos8(nm_beta+1)
  sta s_bhi,y
  lda mos8(nm_eval)
  sta s_elo,y
  lda mos8(nm_eval+1)
  sta s_ehi,y
  lda mos8(nm_depth)
  sta s_depth,y
  lda mos8(nm_check)
  sta s_check,y
  lda mos8(nm_maxq)
  sta s_maxq,y
  lda mos8(nm_ttm)
  sta s_tfrom,y
  lda mos8(nm_ttm+1)
  sta s_tto,y
  lda mos8(nm_ttm+2)
  sta s_tflag,y
  lda nh_open             ; the null move first?
  bne sm_moves
  lda mos8(nm_null)
  beq sm_moves
  lda mos8(nm_depth)
  cmp #2
  bcc sm_moves
  lda mos8(nm_eval)
  cmp mos8(nm_beta)
  lda mos8(nm_eval+1)
  sbc mos8(nm_beta+1)
  bvc 1f
  eor #0x80
1:
  bmi sm_moves
  lda mos8(side)
  jsr has_pieces
  tax
  bne .Lf145
  ldy mos8(s_ply)
  jmp sm_moves
.Lf145:
  ldy mos8(s_ply)
  jmp sm_null

sm_moves:                 ; Y = the ply
  lda #0
  sta s_raise,y
  sta s_legal,y
  sta s_quiets,y
  sta s_stage,y
  sta s_picks,y
  sta s_blow,y            ; -32000
  lda #0x83
  sta s_bhigh,y
  lda mos8(mtop)
  sta s_mlo,y
  sta s_plo,y
  lda mos8(mtop+1)
  sta s_mhi,y
  sta s_phi,y
  lda mos8(nm_ttm)
  ora mos8(nm_ttm+1)
  beq 2f
  jsr ttm_ok              ; could it be played here?
  ldy mos8(s_ply)
  tax
  beq 2f
  lda mos8(mtop)          ; room for it?
  cmp #mos16lo(mv + MV_LAST)
  lda mos8(mtop+1)
  sbc #mos16hi(mv + MV_LAST)
  bcs 3f
  ldy #2
1:
  lda nm_ttm,y
  sta (mtop),y
  dey
  bpl 1b
  lda mos8(mtop)
  clc
  adc #4
  sta mos8(mtop)
  bcc 4f
  inc mos8(mtop+1)
4:
  ldy mos8(s_ply)
  lda #1
  sta s_left,y
  jmp sm_move
2:                        ; (its from and to stay for set_specials' sake: 255 matches no capture)
  lda #0xff
  sta s_tflag,y
3:
  jmp sm_stage

; ---- the next move ----
sm_next:
  ldy mos8(s_ply)
sm_skip:
  lda s_plo,y
  clc
  adc #4
  sta s_plo,y
  bcc 1f
  lda s_phi,y
  adc #0                  ; carry set
  sta s_phi,y
1:
  lda s_left,y
  sec
  sbc #1
  sta s_left,y
  bne .Lf217
  jmp sm_stage
.Lf217:
sm_move:                  ; Y = the ply; there are moves left
  ldx s_plo,y
  stx mos8(P)
  ldx s_phi,y
  stx mos8(P+1)
  lda s_picks,y
  beq 3f
  sec
  sbc #1
  sta s_picks,y
  lda s_left,y
  jsr pick
  ldy #3
  lda (mos8(P)),y
  bne 2f
  ldy mos8(s_ply)         ; nothing but zeros left
  sta s_picks,y
2:
  ldy mos8(s_ply)
3:
  ldx s_stage,y
  dex
  bmi sm_hash
  beq sm_capture
  ; a quiet move
  lda s_legal,y
  beq 4f
  lda s_quiets,y
  cmp s_maxq,y
  bcs sm_done_j
4:
  ldy #3
  lda (mos8(P)),y
  cmp #255                ; the hash move
  beq sm_next
  dey
  lda (mos8(P)),y
  and #7
  bne sm_noisy
  dey
  lda (mos8(P)),y
  tax
  lda board,x
  beq sm_quiet
  ldx mos8(s_ply)         ; a losing capture
  iny
  bne sm_taking           ; always
sm_noisy:                 ; not quiet
  lda #0
  beq sm_try              ; always
sm_hash:
  ldy #1
  lda (mos8(P)),y
  tax
  lda board,x
  bne sm_noisy
  iny
  lda (mos8(P)),y
  and #F_EP + 7
  bne sm_noisy
sm_quiet:
  lda #1
sm_try:                   ; A = is it quiet?
  ldy mos8(s_ply)
  sta s_quiet,y
  jmp sm_make
sm_capture:
  ldx mos8(s_ply)
  ldy #3
  lda (mos8(P)),y
  dey
  cmp #LOSING             ; only losing ones left: on to the next stage with them
  bcs sm_taking
  txa
  tay
  jmp sm_stage_on
sm_taking:                ; X = the ply, Y = 2: the hash move again?
  lda (mos8(P)),y
  cmp s_tflag,x
  bne sm_noisy
  dey
  lda (mos8(P)),y
  cmp s_tto,x
  bne sm_noisy
  dey
  lda (mos8(P)),y
  cmp s_tfrom,x
  bne sm_noisy
  jmp sm_next
sm_done_j:
  jmp sm_done

; ---- the next stage ----
sm_stage:                 ; Y = the ply
  lda mos8(mtop)
  sta s_plo,y
  lda mos8(mtop+1)
  sta s_phi,y
sm_stage_on:              ; the same with moves left, which the new ones follow
  ldx s_stage,y
  inx
  txa
  sta s_stage,y
  dex
  bne 1f
  lda #255                ; captures, scored as generated
  sta s_picks,y
  lda #mos16lo(mv + ROOM) ; room for them?
  cmp mos8(mtop)
  lda #mos16hi(mv + ROOM)
  sbc mos8(mtop+1)
  bcc 4f
  jsr gen_captures
  jmp 5f
4:
  lda #1
  jmp 2f
1:
  dex
  bne sm_done_j
  lda s_legal,y
  beq 3f
  lda s_quiets,y
  cmp s_maxq,y
  bcs sm_done_j
3:                        ; the special moves: killers, then the hash move
  lda s_tfrom,y
  sta spec_from+2
  lda s_tto,y
  sta spec_to+2
  lda s_tflag,y
  sta spec_flag+2
  tya
  asl
  asl
  asl
  tax
  lda killers+4,x
  sta spec_from
  lda killers+5,x
  sta spec_to
  lda killers+6,x
  sta spec_flag
  lda killers,x
  sta spec_from+1
  lda killers+1,x
  sta spec_to+1
  lda killers+2,x
  sta spec_flag+1
  ; only the first few in order (killers and the best history), after which reductions treat
  ; them alike anyway
  lda #8
  sta s_picks,y
  lda #2
2:
  jsr gen
5:
  ldy mos8(s_ply)
  lda mos8(mtop)          ; how many: (mtop - p) / 4
  sec
  sbc s_plo,y
  sta mos8(CNT)
  lda mos8(mtop+1)
  sbc s_phi,y
  lsr
  ror mos8(CNT)
  lsr
  ror mos8(CNT)
  lda mos8(CNT)
  bne .Lf361
  jmp sm_stage
.Lf361:
  sta s_left,y
  jmp sm_move

sm_reduced:               ; by 1, 2 or 3 plies, a killer or with an open window by one less
  lda s_plo,y
  sta mos8(P)
  lda s_phi,y
  sta mos8(P+1)
  ldy #3
  lda (mos8(P)),y
  cmp #KILLER
  lda #0
  bcs 1f
  lda #1
1:
  cpx #LMR_B + 1
  bcc 2f
  adc #0                  ; + 1, as the carry is set
  cpx #LMR_C + 1
  bcc 2f
  adc #0
2:
  sta mos8(CNT)
  ldx mos8(TO)            ; but a piece where a pawn can take it by one more
  lda board,x
  and #7
  cmp #1
  beq 7f
  lda mos8(side)          ; the opponent's by now
  bne 5f
  lda board-15,x
  cmp #1
  beq 6f
  lda board-17,x
  cmp #1
  beq 6f
  bne 7f
5:
  lda board+15,x
  cmp #9
  beq 6f
  lda board+17,x
  cmp #9
  bne 7f
6:
  inc mos8(CNT)
7:
  ldy mos8(s_ply)
  lda mos8(CNT)
  beq 8f
  sec                     ; is beta alpha + 1?
  lda s_blo,y
  sbc s_alo,y
  tax
  lda s_bhi,y
  sbc s_ahi,y
  bne 9f
  dex
  beq 1f
9:
  dec mos8(CNT)
  beq 8f
1:
  lda mos8(CNT)
  eor #0xff               ; depth - 1 - A
  clc
  adc s_depth,y
  sta mos8(nm_depth)
  lda #0
  sta s_step,y
  jmp sm_null_window
8:
  lda #1
  sta s_step,y
  jmp sm_child

; ---- make it ----
sm_illegal:
  jmp sm_next
sm_make:                  ; Y = the ply
  lda s_check,y
  sta mos8(CHK)
  ldy #1
  lda (mos8(P)),y
  sta mos8(TO)
  iny
  lda (mos8(P)),y
  tax
  ldy #0
  lda (mos8(P)),y
  sta mos8(FROM)
  stx mos8(FL)
  jsr try_main
  beq sm_illegal
  ldy mos8(s_ply)
  lda #0
  sta s_hashed,y

  ; the first move with the full window; the others with a null window, reduced if late, and
  ; again with more depth or window as long as they beat alpha
  lda s_quiets,y
  clc
  adc s_quiet,y
  sta s_quiets,y
  ldx s_legal,y
  inx
  txa
  sta s_legal,y
  lda #2
  cpx #1
  beq 4f
  cpx #LMR_A + 1
  bcc 3f
  lda s_stage,y
  cmp #2
  bne 3f
  lda s_check,y
  bne 3f
  lda s_depth,y
  cmp #3
  bcc 3f
  ldy mos8(usp)           ; not a move that gives check
  lda u_check-1,y
  ldy mos8(s_ply)
  cmp #0
  bne 3f
  jmp sm_reduced
3:
  lda #1
4:
  sta s_step,y
sm_child:                 ; to the full depth; A = the step
  tax
  lda s_depth,y
  sec
  sbc #1
  sta mos8(nm_depth)
  cpx #2
  bne sm_null_window
  sec
  lda #0
  sbc s_blo,y
  sta mos8(nm_alpha)
  lda #0
  sbc s_bhi,y
  sta mos8(nm_alpha+1)
  jmp 1f
sm_null_window:           ; -alpha - 1, -alpha
  lda s_alo,y
  eor #0xff
  sta mos8(nm_alpha)
  lda s_ahi,y
  eor #0xff
  sta mos8(nm_alpha+1)
1:
  sec
  lda #0
  sbc s_alo,y
  sta mos8(nm_beta)
  lda #0
  sbc s_ahi,y
  sta mos8(nm_beta+1)
  lda #1
  sta mos8(nm_null)
  inc mos8(s_ply)
  jsr node6502
  dec mos8(s_ply)
  eor #0xff               ; the move's score, kept in nm_eval
  clc
  adc #1
  sta mos8(nm_eval)
  txa
  eor #0xff
  adc #0
  sta mos8(nm_eval+1)
  ldy mos8(s_ply)
  lda s_step,y
  cmp #2
  beq sm_scored
  tax
  lda s_alo,y             ; no better than alpha?
  cmp mos8(nm_eval)
  lda s_ahi,y
  sbc mos8(nm_eval+1)
  bvc 2f
  eor #0x80
2:
  bpl sm_scored
  txa
  beq 4f                  ; reduced: again to the full depth
  lda mos8(nm_eval)       ; a null window: again with the full one, unless it is a cutoff
  cmp s_blo,y
  lda mos8(nm_eval+1)
  sbc s_bhi,y
  bvc 3f
  eor #0x80
3:
  bpl sm_scored
4:
  inx
  txa
  sta s_step,y
  pha
  tya
  pha
  jsr load_totals
  pla
  tay
  pla
  jmp sm_child

sm_worse:
  jmp sm_skip
sm_scored:
  jsr undo_main
  ldy mos8(s_ply)
  lda s_hashed,y
  beq 1f
  jsr key_back
1:
  lda mos8(search_stop)
  beq .Lf521
  jmp sm_done
.Lf521:
  lda s_blow,y            ; a new best?
  cmp mos8(nm_eval)
  lda s_bhigh,y
  sbc mos8(nm_eval+1)
  bvc 1f
  eor #0x80
1:
  bpl sm_worse
  lda mos8(nm_eval)
  sta s_blow,y
  lda mos8(nm_eval+1)
  sta s_bhigh,y
  lda s_plo,y
  sta s_bplo,y
  lda s_phi,y
  sta s_bphi,y
  lda s_alo,y
  cmp mos8(nm_eval)
  lda s_ahi,y
  sbc mos8(nm_eval+1)
  bvc 2f
  eor #0x80
2:
  bpl sm_worse
  lda #1
  sta s_raise,y
  lda mos8(nm_eval)
  sta s_alo,y
  lda mos8(nm_eval+1)
  sta s_ahi,y
  tya
  bne 3f
  jsr sm_getmove
  lda mos8(nm_ttm)        ; at the root: the move to play
  sta root_best
  lda mos8(nm_ttm+1)
  sta root_best+1
  lda mos8(nm_ttm+2)
  sta root_best+2
.ifdef NES
  jsr root_changed        ; nes_main.c: for the screen
.endif
  ldy mos8(s_ply)
3:
  lda s_quiet,y
  beq 5f
  jsr sm_getmove
  jsr reward              ; nm_ttm, nm_ply, nm_depth
  ldy mos8(s_ply)
5:
  lda mos8(nm_eval)
  cmp s_blo,y
  lda mos8(nm_eval+1)
  sbc s_bhi,y
  bvc 4f
  eor #0x80
4:
  bpl .Lf570
  jmp sm_worse
.Lf570:
  lda #2                  ; a cutoff
  sta s_raise,y

sm_done:                  ; Y = the ply
  lda s_mlo,y
  sta mos8(mtop)
  lda s_mhi,y
  sta mos8(mtop+1)
  lda mos8(search_stop)
  bne sm_zero
  lda s_legal,y
  beq sm_none
  lda s_blow,y
  sta mos8(nm_eval)
  lda s_bhigh,y
  sta mos8(nm_eval+1)
  ldx s_raise,y
  lda bounds,x
  sta ts_bound
  jsr sm_getmove
  ldy mos8(s_ply)
  lda s_raise,y
  bne 3f
  ldx s_tflag,y           ; nothing was good: the old hash move is worth more than the least bad
  inx                     ; one, if it could be played
  beq 1f
  dex
  lda s_tto,y
  sta mos8(nm_ttm+1)
  lda s_tfrom,y
  jmp 2f
1:
  sta mos8(nm_ttm+1)      ; none: A = X = 0
2:
  sta mos8(nm_ttm)
  stx mos8(nm_ttm+2)
3:
  jsr tt_store            ; nm_ttm, nm_eval, nm_depth
  ldy mos8(s_ply)
  lda s_blow,y
  ldx s_bhigh,y
  rts
sm_zero:
  lda #0
  tax
  rts
sm_none:
  lda s_check,y
  sta mos8(nm_check)
  sty mos8(nm_ply)
  lda s_elo,y
  sta mos8(nm_eval)
  lda s_ehi,y
  sta mos8(nm_eval+1)
  jmp no_moves
bounds: .byte UPPER, EXACT, LOWER

; SC is a mate's score? Those count from the root, in the hash table from the position: A = 0
; takes the ply out as it is read, 0x80 puts it in to store it
mate_ply:
  tax
  lda mos8(SC+1)
  bmi 2f
  lda #mos16lo(SURE)
  cmp mos8(SC)
  lda #mos16hi(SURE)
  sbc mos8(SC+1)
  bcs 4f
  bcc 3f                  ; always
2:
  lda mos8(SC)
  cmp #mos16lo(-SURE)
  lda mos8(SC+1)
  sbc #mos16hi(-SURE)
  bcs 4f
3:
  txa
  eor mos8(SC+1)
  bmi 1f
  lda mos8(SC)
  sec
  sbc mos8(s_ply)
  sta mos8(SC)
  bcs 4f
  dec mos8(SC+1)
  rts
1:
  lda mos8(SC)
  clc
  adc mos8(s_ply)
  sta mos8(SC)
  bcc 4f
  inc mos8(SC+1)
4:
  rts

; ---- the node's result into the hash table: nm_ttm, nm_eval, nm_depth, ts_bound ----
.macro TTSTORE table
  lda mos8(key+1)
  sta \table + T_LOCK,y
  lda mos8(LOCK2)
  and #LOCK_SQ
  ora mos8(nm_ttm)
  sta \table + T_FROM,y
  lda mos8(LOCK3)
  and #LOCK_SQ
  ora mos8(nm_ttm+1)
  sta \table + T_TO,y
  lda mos8(LOCK2)
  and #TT_LOCK
  ora mos8(DB)
  ora tt_age
  ora ts_bound
  sta \table + T_DB,y
  lda mos8(SC)
  sta \table + T_SCORE0,y
  lda mos8(SC+1)
  sta \table + T_SCORE1,y
  txa
  sta \table + T_CORR,y
.endm
tt_store:
  ldy mos8(key)
  lda mos8(key+2)
  sta mos8(LOCK2)
  asl
  sta mos8(LOCK3)
  lda mos8(nm_depth)
  cmp #TT_DEPTH
  bcc 1f
  lda #TT_DEPTH
1:
  sta mos8(DB)
  ; where: over this position's old entry, unless that is deeper; else over the entry from an older
  ; search, or the shallower one
  lda #0
  sta mos8(SECOND)
  TTFIND tt0, 1f
  jmp 2f
1:
  inc mos8(SECOND)
  TTFIND tt1, 1f
2:
  txa
  and #TT_DEPTH
  cmp mos8(DB)
  beq 4f
  bcc 4f
  lda ts_bound
  cmp #EXACT
  beq 4f
  rts
1:
  lda tt_age              ; the depth plus TT_AGE if of this search
  eor #TT_AGE
  sta mos8(CORR)
  eor tt0 + T_DB,y
  and #TT_AGE + TT_DEPTH
  sta mos8(CORR+1)
  lda mos8(CORR)
  eor tt1 + T_DB,y
  and #TT_AGE + TT_DEPTH
  cmp mos8(CORR+1)
  bcc 4f
  dec mos8(SECOND)
4:
  lda mos8(nm_eval)
  sta mos8(SC)
  lda mos8(nm_eval+1)
  sta mos8(SC+1)
  clc
  adc #mos16hi(SURE)
  cmp #2 * mos16hi(SURE)
  bcc ts_corr
  lda #0x80
  jsr mate_ply
ts_corr:                  ; X = a quarter of the correction, at most 127
  ldx mos8(s_ply)
  lda corr+PLIES+1,x
  bmi 1f
  cmp #2
  bcs 3f
  lsr
  lda corr+1,x
  ror
  lsr
  tax
  jmp 4f
3:
  ldx #127
  bne 4f                  ; always
1:
  sec
  lda #0
  sbc corr+1,x
  sta mos8(CORR)
  lda #0
  sbc corr+PLIES+1,x
  cmp #2
  bcs 3f
  lsr
  lda mos8(CORR)
  ror
  lsr
  eor #0xff
  tax
  inx
  jmp 4f
3:
  ldx #0x81
4:
  lda mos8(nm_ttm+2)      ; an underpromotion is not kept
  and #7
  beq 1f
  cmp #QUEEN
  beq 1f
  lda #0
  sta mos8(nm_ttm)
  sta mos8(nm_ttm+1)
1:
  lda mos8(SECOND)
  bne 1f
  TTSTORE tt0
  rts
1:
  TTSTORE tt1
  rts

; nm_ttm = the best move, nm_ply and nm_depth this node's (Y = the ply)
sm_getmove:
  sty mos8(nm_ply)
  lda s_depth,y
  sta mos8(nm_depth)
  lda s_bplo,y
  sta mos8(P)
  lda s_bphi,y
  sta mos8(P+1)
  ldy #2
1:
  lda (mos8(P)),y
  sta nm_ttm,y
  dey
  bpl 1b
  rts
