; What the cartridge adds to neslib's NMI handler, which has saved A, X and Y. It touches neither the
; PRG banks nor anything in them, as it interrupts the search anywhere.
; (Not .s: the simulator has no screen or controller.)

; The front end's screen updates (nes_main.c): runs of an address (high byte first), a length and
; that many bytes; a high byte of 0 ends them. neslib gets here only when VRAM_UPDATE was set (it
; clears it), with the picture on, right after its sprites. With UI_MAX bytes and the sprites it all
; ends about 1,550 cycles into the 2,270 of the vertical blank.
  .section .nmi.065,"axR",@progbits
  jsr ui_flush

; void ui_flush(void): writes ui_buf and marks it as empty; also called with the picture off.
  .section .text.ui_flush,"ax",@progbits
  .globl ui_flush
ui_flush:
  ldx #0
1:
  lda ui_buf,x
  beq 3f
  sta 0x2006
  lda ui_buf+1,x
  sta 0x2006
  ldy ui_buf+2,x
  inx
  inx
  inx
2:
  lda ui_buf,x
  sta 0x2007
  inx
  dey
  bne 2b
  jmp 1b
3:
  sta ui_buf
  rts

; The controller, every frame while pad_on: the buttons pressed since the last one are added to pad_new,
; so that none is lost however long the search takes to look. While the front end takes them, pad_on is 0.
  .section .nmi.090,"axR",@progbits
  lda pad_on
  beq 5f
  lda #1
  sta 0x4016
  ldx pad_held
  sta pad_held
  lsr
  sta 0x4016
4:
  lda 0x4016
  lsr
  rol pad_held            ; the 1 comes out after eight buttons
  bcc 4b
  txa
  eor #0xff
  and pad_held
  ora pad_new
  sta pad_new
5:
