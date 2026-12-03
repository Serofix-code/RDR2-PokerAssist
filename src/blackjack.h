// blackjack.h - reads RDR2's Story Mode blackjack script (bjack_sp).
//
// Same idea as pokertable.h: the script keeps its table in script locals on
// its thread's stack, and the slot numbers below (build 1.0.1491.50) come from
// the open-source BlackjackCheat mod (github.com/Evasion3356/BlackjackCheat),
// whose author traced them in the decompiled bjack_sp and confirmed them live.
//
//   uLocal_14             root (slot 14)
//   uLocal_14.f_9         your seat                          -> slot 23
//   uLocal_14.f_756       live table T                       -> slot 770
//   T.f_2                 dealer hand (card 0 = hole card)   -> slot 772
//   T.f_27[s]             seats, 4 of them, 60 slots each    -> slot 798 + 60s
//   T.f_592               deck: 52 cards, cursor at f_105    -> slot 1362
//
// A hand is an 11-card array (size word, then {rank, suit} pairs) followed by
// the card count at +23 and the game's own total at +24. Cards use the same
// {rank 2..14, suit 0..3} pairs as poker. One 52-card deck is dealt in order
// from the cursor, so every card still to come is already known.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace bj {

constexpr uint32_t kMySeat = 23;
constexpr uint32_t kTable = 770;
constexpr uint32_t kDealer = kTable + 2;          // hand struct
constexpr uint32_t kSeatsSize = kTable + 27;      // array size word, = 4
constexpr uint32_t kSeats = kTable + 28;          // seat s at +60s
constexpr uint32_t kSeatStride = 60;
constexpr uint32_t kSeatOccupied = 0;             // -1 = empty
constexpr uint32_t kSeatBankroll = 1;             // cents
constexpr uint32_t kSeatCurrent = 3;              // hand being played: -1 waiting, == count when done
constexpr uint32_t kSeatBets = 5;                 // f_4[h] (after its size word), cents
constexpr uint32_t kSeatHands = 9;                // f_8[h] (after its size word), 25 slots each
constexpr uint32_t kSeatHandCount = 59;
constexpr uint32_t kHandStride = 25;
constexpr uint32_t kHandCards = 1;                // card i at +1+2i (after the size word, = 11)
constexpr uint32_t kHandCount = 23;
constexpr uint32_t kDeck = kTable + 592;          // array size word, = 52
constexpr uint32_t kDeckCards = kDeck + 1;        // card i at +2i
constexpr uint32_t kDeckCursor = kDeck + 105;
constexpr uint32_t kDeckCount = kDeck + 106;
constexpr int kSeatCount = 4;

struct Seat {
    bool occupied = false;
    int current = -1;
    int bankroll = 0;
    std::vector<std::vector<int>> hands;   // poker::card values
    std::vector<int> bets;
};

struct Snapshot {
    bool atTable = false;
    bool layoutOk = false;
    std::string problem;
    int mySeat = -1;
    std::vector<int> dealer;     // [0] = hole card, [1] = up card, then draws
    Seat seats[kSeatCount];
    std::vector<int> upcoming;   // undealt deck, next card first
    int cursor = -1;
    bool myTurn = false;         // one of your hands is being played now
    int myHand = -1;             // which one; before your turn, the hand you'll play first
    bool myDone = false;         // all your hands have been played
};

struct Total { int value = 0; bool soft = false; };
Total Score(const std::vector<int>& cards);   // best blackjack total
std::string Describe(const std::vector<int>& cards);   // "Kd 7c (17)"

// What happens if you take `hits` more cards now and then stand, given the
// known deck. Players after you are modelled as "hit below 17" (exact when
// nobody is left to play after you).
struct Plan {
    bool valid = false;
    int hits = 0;            // cards to take, 0 = stand now
    bool dbl = false;        // take one card as a double
    int outcome = 0;         // 1 win, 0 push, -1 lose
    int mine = 0;            // your final total
    int dealer = 0;          // dealer's final total
    bool exact = true;       // false if other players still act before the dealer
};
Plan BestPlay(const Snapshot& s);

Snapshot ReadStack(const uint64_t* stack, uint32_t slots);

// On your turn: reorders the undealt deck so your best play wins. Swaps whole
// cards, so the deck stays a valid 52-card deck. `note` says what it did.
bool RigStack(uint64_t* stack, uint32_t slots, uint64_t seed, int tries, std::string& note);

} // namespace bj
