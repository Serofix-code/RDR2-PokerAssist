# PokerAssist

A ScriptHookRDR2 mod for the card games in Red Dead Redemption 2 Story Mode. Works at poker and blackjack tables.

Poker:
- See every opponent's hole cards and the board cards that are coming.
- The panel tells you to raise, call or fold, and who beats you if you'd lose.
- Auto-win (or F9) reorders the undealt deck so the flop, turn and river make you the winner.

Blackjack:
- See the dealer's face-down card and the next cards in the deck.
- The panel tells you to hit, stand or double, and what you and the dealer will end on.
- Auto-win (or F9) reorders the deck on your turn so you win the hand.

There's nothing to set up. Sit down at a table and the panel shows up on the right.

Story Mode only. Built for RDR2 PC 1.0.1491.50 (the current Steam and Rockstar build). If a game update moves things around, the panel says so instead of showing wrong cards.

## Install

1. Install [ScriptHookRDR2](http://www.dev-c.com/rdr2/scripthookrdr2/) (`ScriptHookRDR2.dll` and `dinput8.dll` next to `RDR2.exe`).
2. Put `PokerAssist.asi` and `PokerAssist.ini` from [Releases](../../releases) next to `RDR2.exe`.
3. Start Story Mode and sit at a poker or blackjack table.

## Keys

| Key | |
|---|---|
| F7 | Menu |
| F9 | Rig this hand |
| Arrows, Enter, Backspace | Move around the menu |

Keys and defaults can be changed in `PokerAssist.ini`.

## How it works

Each minigame is run by one of the game's own scripts: `poker_sp` and `bjack_sp`. A script keeps its variables ("script locals") on its thread's stack in 8-byte slots at fixed positions. The mod finds the game's list of script threads with a byte signature, picks the right script by its name hash (`joaat`), and reads the table straight out of those slots.

Cards are two slots, `{rank 2..14, suit}` (suits 0 hearts, 1 diamonds, 2 spades, 3 clubs). Both games deal from a single 52-card deck in order from a cursor, without burning cards, so every card that's still to come is already sitting in the deck. That's what makes the predictions exact, and it's why rigging is just swapping undealt cards around. The deck is still a normal 52-card deck afterwards.

Poker slots ([src/pokertable.h](src/pokertable.h)):

| | Slot |
|---|---|
| Your seat | 137 |
| Table | 1404 |
| Board cards / face-up count | 1420 + 2i / 1442 |
| Seat *s* (6 seats, 56 slots each) | 1444 + 56s, hole cards at +8, state at +6 |
| Deck / cursor | 2011 + 2i / 2115 |

Blackjack slots ([src/blackjack.h](src/blackjack.h)):

| | Slot |
|---|---|
| Your seat | 23 |
| Table | 770 |
| Dealer hand (card 0 is the face-down one) | 772, cards at 773 + 2i, count at 795 |
| Seat *s* (4 seats, 60 slots each) | 798 + 60s, hands at +9 (25 slots each), hand count at +59 |
| Deck / cursor | 1363 + 2i / 1467 |

In blackjack the players after you also draw from the deck before the dealer. The advice assumes they hit below 17 and says "guess" when that matters. When you're the last to play it's exact.

## Credits

The slot numbers weren't guessed. They come from other people's research:

- [Evasion3356/PokerCheat](https://github.com/Evasion3356/PokerCheat): traced the `poker_sp` locals in the decompiled script and confirmed them in game. All the poker slot numbers come from there.
- [Evasion3356/BlackjackCheat](https://github.com/Evasion3356/BlackjackCheat): the same for `bjack_sp`. All the blackjack slot numbers, the dealer's card order and the "stands on all 17s" rule come from there, as does the trick for drawing text in the game's own fonts.
- [YimMenu/HorseMenu](https://github.com/YimMenu/HorseMenu): the byte signature for the script thread list.
- [YimMenu/RDR-Classes](https://github.com/YimMenu/RDR-Classes): the `scrThread` layout (hash at +0x0C, stack size at +0x58, stack at +0x6B8).
- [Red-Mods/RDR2-Decompiled-Scripts](https://github.com/Red-Mods/RDR2-Decompiled-Scripts): the decompiled scripts.
- [alloc8or/rdr3-nativedb-data](https://github.com/alloc8or/rdr3-nativedb-data): native hashes.
- [ScriptHookRDR2](http://www.dev-c.com/rdr2/scripthookrdr2/) by Alexander Blade.

Only facts were taken from these (slot numbers, offsets, a signature, native hashes). The code here is my own.

Notes on dominoes and Five Finger Fillet, which could be next, are in [docs/MINIGAMES.md](docs/MINIGAMES.md).

### The old approach

The first version looked for your cards the way Cheat Engine does, by scanning memory for them hand after hand ([src/scanner.cpp](src/scanner.cpp)). It never locked on reliably, because it looked for each card as one number while the game stores a rank slot and a suit slot. It's still in the menu under Advanced as a fallback for other game builds, and Manual cards runs the poker advice on cards you type in.

## Build

Run `build.bat` (needs Visual Studio 2022 or the Build Tools). It builds and runs the offline tests in `tests/tests.cpp`, which use fake poker and blackjack tables, then builds `build\PokerAssist.asi`.

## License

[MIT](LICENSE)
