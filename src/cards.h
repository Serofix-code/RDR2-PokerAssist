// cards.h - card model, 7-card hand evaluator, equity and advice.
// Pure C++, no game dependencies (unit tested in tests/tests.cpp).
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace poker {

// Card index = rank * 4 + suit.
// rank: 0..12 = 2,3,4,5,6,7,8,9,T,J,Q,K,A    suit: 0..3 = c,d,h,s
constexpr int NO_CARD = -1;
inline int Rank(int c) { return c >> 2; }
inline int Suit(int c) { return c & 3; }
inline int MakeCard(int rank, int suit) { return rank * 4 + suit; }
inline bool IsCard(int c) { return c >= 0 && c < 52; }

std::string CardStr(int c);                    // "As", "Td", "--"
std::string CardName(int c);                   // "Ace of Spades", "10 of Diamonds"
int ParseCard(const std::string& s);           // "As" -> card, NO_CARD on error
std::string CardsStr(const std::vector<int>& cards);

// Score of the best 5-card hand out of n (5..7) cards. Higher is better.
// Layout: category << 20 | five 4-bit tie-break ranks.
uint32_t Evaluate(const int* cards, int n);
inline int Category(uint32_t score) { return int(score >> 20); }
std::string CategoryName(int category);        // "Two Pair", ...
std::string DescribeScore(uint32_t score);     // "Two Pair, Kings and Sevens"
// Best hand of hole + board (board >= 3), or the starting hand ("Ace-King suited").
std::string DescribeHand(const int hole[2], const std::vector<int>& board);

struct Opponent {
    int cards[2] = {NO_CARD, NO_CARD};         // both NO_CARD = unknown hand
};

struct Advice {
    bool valid = false;
    double equity = 0.0;          // 0..1 share of the pot you win on average
    bool exact = false;           // enumerated instead of sampled
    int knownOpponents = 0;
    int unknownOpponents = 0;
    std::string handName;         // what you hold right now
    std::string action;           // FOLD / CHECK / CALL / RAISE / ALL IN
    std::string detail;           // pot-odds line
    std::vector<int> outs;        // next cards that put / keep you ahead
    std::string outsLabel;        // explanation of what the outs mean
    bool aheadNow = false;        // only meaningful when all opponents are known
};

// hole: your two cards. board: 0..5 cards. opponents: known (both cards set) or
// unknown (both NO_CARD). iterations: Monte Carlo samples when not exact.
Advice Advise(const int hole[2], const std::vector<int>& board,
              const std::vector<Opponent>& opponents, int iterations, uint64_t seed);

// Best hole cards to hold given the board, avoiding `blocked` cards.
// Board of 5 -> the nuts. Fewer -> strongest made hand (pocket aces preflop).
bool BestRiggedHole(const std::vector<int>& board, const std::vector<int>& blocked, int out[2]);

// Weakest hole cards for an opponent given the board, avoiding `blocked` cards.
bool WorstHole(const std::vector<int>& board, const std::vector<int>& blocked, int out[2]);

} // namespace poker
