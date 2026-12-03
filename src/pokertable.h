// pokertable.h - reads RDR2's own poker script (poker_sp) instead of scanning memory.
//
// Story Mode poker runs as the script "poker_sp". Its variables ("script
// locals") live on that script thread's stack, one 8-byte slot each, at fixed
// slot numbers. The slots below are for game build 1.0.1491.50. They come from
// the decompiled poker_sp script, as traced and live-tested by the open-source
// PokerCheat mod (github.com/Evasion3356/PokerCheat).
//
// Card = two slots {rank 2..14, suit 0=Hearts 1=Diamonds 2=Spades 3=Clubs}, -1 = none.
// The deck is dealt in order from a cursor with no burn cards, so the rest of
// the board can be predicted, and rearranged before it's dealt.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ptable {

// Slot numbers (build 1491.50). Table "B" is the poker engine's own copy.
constexpr uint32_t kMySeat = 137;              // uLocal_14.f_114.f_9
constexpr uint32_t kTable = 1404;              // uLocal_14.f_114.f_1276
constexpr uint32_t kBoardSize = kTable + 15;   // array size word, = 11
constexpr uint32_t kBoardCards = kTable + 16;  // card i at +2i
constexpr uint32_t kBoardReveal = kTable + 38; // f_15.f_23: cards on the table (0/3/4/5)
constexpr uint32_t kSeatsSize = kTable + 39;   // array size word, = 6
constexpr uint32_t kSeats = kTable + 40;       // seat s at +56s
constexpr uint32_t kSeatStride = 56;
constexpr uint32_t kSeatState = 6;             // -1 empty, 0 playing, 1 folded, 2 all-in
constexpr uint32_t kSeatCards = 8;             // f_7 array: card i at +2i
constexpr uint32_t kDeckSize = kTable + 606;   // array size word, = 52
constexpr uint32_t kDeckCards = kTable + 607;  // card i at +2i
constexpr uint32_t kDeckCursor = kTable + 711; // f_606.f_105: next card to deal
constexpr uint32_t kMinStack = kTable + 713;
constexpr int kSeatCount = 6;

uint32_t Joaat(const char* s);

// Game card <-> poker::card (rank*4 + suit, suits c,d,h,s).
int FromGame(int64_t rank, int64_t suit);    // -1 if not a valid card
void ToGame(int card, int64_t& rank, int64_t& suit);

struct SeatInfo {
    int seat = -1;
    int state = -1;                    // -1 empty, 0 playing, 1 folded, 2 all-in
    int cards[2] = {-1, -1};
};

struct Snapshot {
    bool atTable = false;              // poker_sp is running
    bool layoutOk = false;             // its variables look like build 1491.50's
    std::string problem;               // why not, if !layoutOk
    int mySeat = -1;
    int mine[2] = {-1, -1};
    std::vector<SeatInfo> opponents;   // occupied seats other than yours
    std::vector<int> board;            // cards on the table now
    std::vector<int> finalBoard;       // board + the deck's next cards, 5 when predictable
    int cursor = -1;
};

// Pure parts, testable against a fake stack.
Snapshot ReadStack(const uint64_t* stack, uint32_t slots);

// Rearranges the undealt deck so the rest of the board makes you win against
// every opponent still in the hand. Picks the best hand for you among `tries`
// random boards. Returns false if no winning board was found (or the hand
// can't be rigged now). `note` explains what happened.
bool RigStack(uint64_t* stack, uint32_t slots, uint64_t seed, int tries, std::string& note);

// Live game: finds poker_sp's stack. nullptr when not at a table.
// `slots` gets the stack size. Logs through `log` once if the lookup fails.
uint64_t* FindPokerStack(uint32_t& slots, std::string& error);

// Same for any script, by joaat(name) (blackjack uses "bjack_sp").
uint64_t* FindScriptStack(uint32_t hash, uint32_t& slots, std::string& error);

} // namespace ptable
