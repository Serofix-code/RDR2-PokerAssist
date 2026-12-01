# PokerAssist: RDR2 Story Mode poker mod

A ScriptHookRDR2 script for Red Dead Redemption 2 **Story Mode** poker. It adds:

- **Peek**: shows every opponent's hole cards and the board cards that are coming next.
- **Advisor**: reads how the hand will end and tells you plainly: **RAISE – you WIN at showdown** or **FOLD – you lose** (and to whom). If it can't see the whole board, it shows your win chance, what to do, and your outs instead.
- **Auto-win**: right after the deal it reorders the undealt deck so the flop, turn and river give you the winning hand. Your own cards aren't touched, so the cards on the table match what the game scores.

You don't need to calibrate anything. The mod reads the game's own poker data as soon as you sit down.

> **Story Mode only.** ScriptHookRDR2 doesn't run in Red Dead Online, and this mod isn't meant for it.
> **Game version:** made for RDR2 PC **1.0.1491.50** (the current Steam/Rockstar build). If another build moves the game's data around, the mod says so on screen and falls back to the manual advisor.

## Install

1. Install [ScriptHookRDR2](http://www.dev-c.com/rdr2/scripthookrdr2/) (`ScriptHookRDR2.dll` + `dinput8.dll` next to `RDR2.exe`).
2. Download `PokerAssist.asi` and `PokerAssist.ini` from [Releases](../../releases) and put them next to `RDR2.exe`.
3. Start Story Mode and sit at a poker table. The **PEEK** and **ADVISOR** panels appear at the top right.

## Keys

| Key | Does |
|---|---|
| F7 | Open / close the menu (turn Peek, Advisor and Auto-win on or off) |
| F9 | Rig this hand now (stack the deck so you win) |
| Up / Down, Left / Right, Enter, Backspace | Use the menu |

You can change the keys and the defaults in `PokerAssist.ini`.

## How it works

Story Mode poker is run by one of the game's own scripts, **`poker_sp`**. Like every RAGE script, it keeps its variables ("script locals") on its thread's stack, in 8-byte slots at fixed positions. The mod:

1. Finds the game's list of running script threads, using a byte signature in `RDR2.exe`.
2. Picks the thread whose script hash is `joaat("poker_sp")`, and reads its stack.
3. Reads the table at fixed slot numbers ([src/pokertable.h](src/pokertable.h)):

| What | Slot (build 1491.50) |
|---|---|
| Your seat number | 137 |
| Table (the poker engine's copy) | 1404 |
| Board cards / how many are face up | 1420 + 2i / 1442 |
| Seat *s* (6 seats, 56 slots each) | 1444 + 56s; hole cards at +8, state at +6 |
| Deck (52 cards) / next card to deal | 2011 + 2i / 2115 |

A card is two slots: `{rank 2..14, suit}` with suits `0=Hearts 1=Diamonds 2=Spades 3=Clubs`, and `-1` for "no card". The deck is dealt in order from the cursor with no burn cards. So the rest of the board is just the next cards in the deck, and the mod can predict it. **Auto-win** tries random selections of the undealt cards and keeps the one that beats every opponent still in the hand with your best possible hand. It then swaps those cards into the next deal positions. The deck is still a full, valid 52-card deck afterwards.

## Where the knowledge came from (credits)

None of this was guessed. It comes from other people's open research, and this project wouldn't exist without it:

- **[Evasion3356/PokerCheat](https://github.com/Evasion3356/PokerCheat)**: a Story Mode poker mod for build 1491.50. Its author traced the `poker_sp` script locals in the decompiled script and confirmed them live in the game. That covers the table location (`uLocal_14.f_114.f_1276`), the board, seat and deck layouts, the suit numbering, the deck cursor, and the fact that there are no burn cards. **All the slot numbers above come from that project.**
- **[YimMenu/HorseMenu](https://github.com/YimMenu/HorseMenu)**: the byte signature for the script thread list, `48 8D 0D ? ? ? ? E8 ? ? ? ? EB 0B 8B 0D` (a `lea rcx,[rip+X]` pointing at the `rage::atArray<scrThread*>`).
- **[YimMenu/RDR-Classes](https://github.com/YimMenu/RDR-Classes)**: the layout of `rage::scrThread` / `scrThreadContext`: thread id at `+0x08`, script hash at `+0x0C`, stack size at `+0x58`, stack pointer at `+0x6B8`.
- **[Red-Mods/RDR2-Decompiled-Scripts](https://github.com/Red-Mods/RDR2-Decompiled-Scripts)**: decompiled RDR2 scripts, poker included, for reading how the game's poker logic works.
- **[ScriptHookRDR2](http://www.dev-c.com/rdr2/scripthookrdr2/)** by Alexander Blade: runs `.asi` scripts and gives access to the game's native functions.

Only facts (slot numbers, offsets, a byte signature) were taken from these projects. All of the code here is written from scratch.

### What didn't work (and why it's still in the code)

The first version tried to find the cards the way Cheat Engine does: scan all memory for your two cards, then narrow it down hand by hand ([src/scanner.cpp](src/scanner.cpp)). In the real game it never locked on, and it produced false matches. It searched for a card stored as *one* number, but the game stores each card as a *rank slot plus a suit slot*. The scanner is still there as a fallback (F7 > Calibrate) for builds where the slot numbers above are wrong. **Manual cards** (F7 > Manual) runs the advisor on cards you type in, with no memory reading at all.

## Build

Run `build.bat`. It needs Visual Studio 2022 or its Build Tools. It builds and runs the offline tests (`tests/tests.cpp`, including a fake `poker_sp` stack), then builds `build\PokerAssist.asi`.

## Files

- `src/pokertable.*`: finds the `poker_sp` script, reads the table, predicts the board, stacks the deck
- `src/cards.*`: hand evaluator, win chance, advice
- `src/main.cpp`: overlays, menu, hotkeys, auto-win, settings
- `src/shv.h`: ScriptHookRDR2 binding (exports looked up at runtime, no SDK needed) and drawing natives
- `src/scanner.*`: the old memory-scan calibration (fallback)
- `tests/tests.cpp`: offline tests

## License

[MIT](LICENSE). Do what you like with it.
