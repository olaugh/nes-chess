# NES chess engine: host build (testing, UCI), mos-sim build (6502 cycle counts), NES ROM.
# Run from the repository root: make -C nes
MOS ?= $(HOME)/llvm-mos/bin
B := build
ASM := gen6502.s make6502.s eval6502.s qs6502.s search6502.s
HDR := engine.h tables.h params.h
# tuned eval: src/hce.c built with -DHCE_PLAIN_MOB, `hcetune data/d1/labeled.txt 2 25 63`
WEIGHTS ?= weights.h
NESFLAGS ?= # extra flags for the ROM

.PHONY: all host sim nes clean
all: host sim

tables.h: ../tools/nes_tables.py ../tools/king_tables.py $(WEIGHTS) kings.txt
	cd .. && python3 tools/nes_tables.py nes/$(WEIGHTS) > nes/tables.h

$(B):
	mkdir -p $(B)

host: $(B)/nesengine
$(B)/nesengine: engine.c host_main.c book.c book.bin $(HDR) | $(B)
	cc -O2 -std=gnu99 -Wall -Wextra -Wno-c23-extensions -o $@ engine.c host_main.c

sim: $(B)/nesengine.sim
$(B)/nesengine.sim: engine.c host_main.c $(ASM) $(HDR) | $(B)
	$(MOS)/mos-sim-clang -Os -flto -std=gnu99 -Wall -o $@ engine.c host_main.c $(ASM)

clean:
	rm -rf $(B) tables.h

chr.c: ../tools/nes_chr.py
	python3 ../tools/nes_chr.py > chr.c

# The ROM: engine + front end; ENGINE_NES puts the big arrays in PRG-RAM.
nes: $(B)/neschess.nes
$(B)/neschess.nes: engine.c nes_main.c chr.c book.c bookdata.S nmi.S book.bin $(ASM) $(HDR) | $(B)
	$(MOS)/mos-nes-mmc3-clang -Os -flto -std=gnu99 -DENGINE_NES -DTIME_MASK=15 -Wa,--defsym,NES=1 $(NESFLAGS) -o $@ engine.c nes_main.c chr.c $(ASM) bookdata.S nmi.S -lneslib
	python3 ../tools/nes_banks.py $@ $(WEIGHTS)
	$(MOS)/llvm-nm $@.elf | grep -E " (mailbox|board|side)$$" > $(B)/neschess.syms
	printf '%04x A mailbox_text\n' $$(sed -n 's/^#define TEXT_MAX \([0-9]*\).*/\1/p' nes_main.c) >> $(B)/neschess.syms
	echo '0001 A mailbox_book' >> $(B)/neschess.syms # nes_uci.py: this one has a book
	@# main moves the C soft stack to $$8000 (top of PRG-RAM): keep 320 bytes free below it
	@python3 ../tools/nes_ramcheck.py $@.elf
