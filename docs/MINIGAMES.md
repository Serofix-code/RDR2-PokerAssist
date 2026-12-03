# Other Story Mode minigames: research notes

Research for adding blackjack, dominoes and Five Finger Fillet support later. All three have public, live-tested research by **Evasion3356**, the same author whose PokerCheat gave us the poker layout. Everything is for RDR2 PC build **1.0.1491.50**.

None of these repos has a license file, so by default the code is "all rights reserved". Like the poker support, we'd reuse only facts (script names, slot numbers, layouts), write our own code, and credit the source. It's worth asking the author before a public release.

## Blackjack: [Evasion3356/BlackjackCheat](https://github.com/Evasion3356/BlackjackCheat)

- Script: `bjack_sp`
- Same approach as poker: script locals on the thread stack, cards stored as `{rank 2..14, suit}` pairs.
- Root `uLocal_14`. Your seat: slot **23** (`uLocal_14.f_9`). Bet limits (in cents): slots 28 (min) and 29 (max).
- Live table: `uLocal_14.f_756`. The dealer hand's card array size word is slot **772**, and dealer card 0 is slot 773.
- Seats: 4 of them, stride 60, starting at slot **798** (798, 858, 918, 978). Per seat:
  - bankroll in cents at `f_1`
  - bet per hand at `f_4[h]`
  - hands at `f_8[h]` (stride 25, at most 2 after a split)
  - hand count at `f_59`
- Hand: up to 11 cards at `[i]` (stride 2), card count at `f_23`, the game's own hand value at `f_24`.
- Deck: `table.f_592`, a single 52-card deck with the next-card cursor at `f_105`. **The next cards can be predicted**, the same way as in poker. That would give a "hit or stand: you WILL bust / win" advisor and deck stacking.

## Dominoes: [Evasion3356/DominoesCheat](https://github.com/Evasion3356/DominoesCheat)

- Script: `dominoes_sp`
- Table is `uLocal_15`. Seats at `f_149[seat]` with stride 44. Per seat: hand count at `f_3`, tiles at `f_4[j]` (up to 19).
- Boneyard at `Round.f_684` (5 bits per tile), deal cursor at `Round.f_699`, whose turn it is at `f_14`.
- Tile props (scene `f_1330`, then `f_746`) also reveal which seat owns each tile.
- The repo includes a move-search AI (`DominoSearch.h`), which is useful for a "best move" advisor.

## Five Finger Fillet: [Evasion3356/FFFCheat](https://github.com/Evasion3356/FFFCheat)

- Script: `fillet_sp`
- This one is different: it **patches the script's bytecode** (for example, "any valid button counts as the right one"). Every patch first checks the original bytes, so it refuses to patch a different build.
- No card data is involved. It's a separate kind of mod, and simpler to port.

## Plan

1. Blackjack: done, see `src/blackjack.*`.
2. Dominoes: show the other players' tiles, plus a best-move hint.
3. Five Finger Fillet: optional bytecode patches, guarded by the original-bytes check.
