# NES Chess

A strong chess engine for an unmodified Nintendo Entertainment System: 1980s hardware, 21st-century chess.

**[Play it in your browser](https://olaugh.github.io/nes-chess/)** or [download the ROM](docs/nes-chess.nes) (768 KB) for your own emulator.

## How strong is it?

At 10 minutes of NES time for 60 moves, in emulated matches:

| Opponent | Games | Score |
|---|---|---|
| Stockfish 16 limited to 2000 Elo, opening book on | 800 | 60.9% (about 2077 on that scale) |
| Stockfish 16 limited to 2000 Elo, opening book off | 400 | 49.6% |

Stockfish had 0.1 seconds a move. Its limited levels are not human ratings, so read these as a comparison, not as a FIDE rating.

## Playing

| Button | What it does |
|---|---|
| D-pad | Moves the cursor |
| A | Picks up a piece and puts it down |
| B | Cancels |
| Start | Options |
| Select | The NES makes the move for the side whose turn it is; press it first to play Black |

The options show what the NES is thinking, let it think on your time, set a clock for each side (up to 60 minutes for 60 moves), and start a new game.

When your pawn promotes, choose the piece with left and right, then press A.

Known limits: draws by repetition or the 50-move rule are not announced. It has been tested in emulators, not yet on a real console.

## How it works

The cartridge is an MMC3 board with 512 KB of program ROM, 256 KB of CHR ROM (graphics and the opening book) and 8 KB of extra RAM. The engine is written in C for [llvm-mos](https://llvm-mos.org/), with the busiest parts in 6502 assembly.

- **Search:** alpha-beta with a null window, iterative deepening and aspiration windows; hash table; killer moves and history; null-move, reverse futility, futility and late-move pruning; late-move reductions; capture search. It looks at about 400 positions a second.
- **Evaluation:** computer-tuned piece placement, mobility, pawns, king safety and threats. Where a rough estimate will do, it uses one corrected by what the full evaluation found a move earlier.
- **Opening book:** about 23,800 positions, made with Stockfish's help.
- **Time:** spends more of its clock on hard moves.

The same C code builds as a PC program, which checks the assembly: both must search exactly the same tree.

## Building

You need the [llvm-mos SDK](https://github.com/llvm-mos/llvm-mos-sdk), Python 3 and make.

```
make -C nes nes MOS=/path/to/llvm-mos/bin    # the cartridge: nes/build/neschess.nes
make -C nes host                             # the engine as a PC program that speaks UCI
```

| Folder | Contents |
|---|---|
| `nes/` | The game: engine, assembly, screen and controller code, tuned weights, opening book |
| `tools/` | Table and graphics generators, the opening-book builder, a match runner, and `nes_uci.py`, which lets chess programs play the cartridge (needs the [cynes](https://pypi.org/project/cynes/) emulator) |
| `docs/` | The web page |

## Credits

The web page uses [jsnes](https://github.com/bfirsh/jsnes) (Apache License 2.0, see `docs/jsnes-LICENSE.txt`). The ROM is built with the llvm-mos SDK and its version of neslib. This is a hobby project, not connected with Nintendo.
