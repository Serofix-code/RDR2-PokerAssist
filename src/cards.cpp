// cards.cpp - see cards.h
#include "cards.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>

namespace poker {

static const char kRankChars[] = "23456789TJQKA";
static const char kSuitChars[] = "cdhs";
static const char* kRankNames[] = {"Two", "Three", "Four", "Five", "Six", "Seven", "Eight",
                                   "Nine", "Ten", "Jack", "Queen", "King", "Ace"};
static const char* kRankPlural[] = {"Twos", "Threes", "Fours", "Fives", "Sixes", "Sevens", "Eights",
                                    "Nines", "Tens", "Jacks", "Queens", "Kings", "Aces"};

std::string CardStr(int c) {
    if (!IsCard(c)) return "--";
    std::string s;
    s += kRankChars[Rank(c)];
    s += kSuitChars[Suit(c)];
    return s;
}

std::string CardName(int c) {
    if (!IsCard(c)) return "(none)";
    static const char* ranks[] = {"2", "3", "4", "5", "6", "7", "8", "9", "10", "Jack", "Queen", "King", "Ace"};
    static const char* suits[] = {"Clubs", "Diamonds", "Hearts", "Spades"};
    return std::string(ranks[Rank(c)]) + " of " + suits[Suit(c)];
}

int ParseCard(const std::string& s) {
    if (s.size() != 2) return NO_CARD;
    char r = (char)toupper((unsigned char)s[0]);
    char su = (char)tolower((unsigned char)s[1]);
    if (r == '1') r = 'T';
    int rank = -1, suit = -1;
    for (int i = 0; i < 13; ++i) if (kRankChars[i] == r) rank = i;
    for (int i = 0; i < 4; ++i) if (kSuitChars[i] == su) suit = i;
    if (rank < 0 || suit < 0) return NO_CARD;
    return MakeCard(rank, suit);
}

std::string CardsStr(const std::vector<int>& cards) {
    std::string out;
    for (size_t i = 0; i < cards.size(); ++i) {
        if (i) out += ' ';
        out += CardStr(cards[i]);
    }
    return out;
}

// ---------------------------------------------------------------- evaluator

static int PopCount(uint32_t v) {
    int n = 0;
    while (v) { v &= v - 1; ++n; }
    return n;
}

// Highest straight in a 13-bit rank mask; returns top rank or -1. Wheel (A-5) -> 3.
static int StraightTop(uint32_t mask) {
    uint32_t m = (mask << 1) | ((mask >> 12) & 1u); // bit 0 = ace-low
    for (int t = 13; t >= 4; --t)
        if (((m >> (t - 4)) & 0x1Fu) == 0x1Fu) return t - 1;
    return -1;
}

static uint32_t Pack(int cat, int a = 0, int b = 0, int c = 0, int d = 0, int e = 0) {
    return (uint32_t(cat) << 20) | (uint32_t(a) << 16) | (uint32_t(b) << 12) |
           (uint32_t(c) << 8) | (uint32_t(d) << 4) | uint32_t(e);
}

// Highest `count` ranks present in mask, skipping ranks in `skip`.
static void TopRanks(uint32_t mask, uint32_t skip, int count, int* out) {
    int n = 0;
    for (int r = 12; r >= 0 && n < count; --r)
        if ((mask >> r & 1u) && !(skip >> r & 1u)) out[n++] = r;
    while (n < count) out[n++] = 0;
}

uint32_t Evaluate(const int* cards, int n) {
    int cnt[13] = {};
    uint32_t suitMask[4] = {};
    uint32_t all = 0;
    for (int i = 0; i < n; ++i) {
        int c = cards[i];
        if (!IsCard(c)) continue;
        cnt[Rank(c)]++;
        suitMask[Suit(c)] |= 1u << Rank(c);
        all |= 1u << Rank(c);
    }
    int flushSuit = -1;
    for (int s = 0; s < 4; ++s)
        if (PopCount(suitMask[s]) >= 5) flushSuit = s;
    if (flushSuit >= 0) {
        int t = StraightTop(suitMask[flushSuit]);
        if (t >= 0) return Pack(8, t);
    }
    int quad = -1, trips[2] = {-1, -1}, nt = 0, pairs[3] = {-1, -1, -1}, np = 0;
    for (int r = 12; r >= 0; --r) {
        if (cnt[r] == 4 && quad < 0) quad = r;
        else if (cnt[r] == 3 && nt < 2) trips[nt++] = r;
        else if (cnt[r] == 2 && np < 3) pairs[np++] = r;
    }
    int k[5];
    if (quad >= 0) {
        TopRanks(all, 1u << quad, 1, k);
        return Pack(7, quad, k[0]);
    }
    if (nt >= 1 && (nt >= 2 || np >= 1)) {
        int pr = -1;
        if (nt >= 2) pr = trips[1];
        if (np >= 1 && pairs[0] > pr) pr = pairs[0];
        return Pack(6, trips[0], pr);
    }
    if (flushSuit >= 0) {
        TopRanks(suitMask[flushSuit], 0, 5, k);
        return Pack(5, k[0], k[1], k[2], k[3], k[4]);
    }
    int st = StraightTop(all);
    if (st >= 0) return Pack(4, st);
    if (nt == 1) {
        TopRanks(all, 1u << trips[0], 2, k);
        return Pack(3, trips[0], k[0], k[1]);
    }
    if (np >= 2) {
        TopRanks(all, (1u << pairs[0]) | (1u << pairs[1]), 1, k);
        return Pack(2, pairs[0], pairs[1], k[0]);
    }
    if (np == 1) {
        TopRanks(all, 1u << pairs[0], 3, k);
        return Pack(1, pairs[0], k[0], k[1], k[2]);
    }
    TopRanks(all, 0, 5, k);
    return Pack(0, k[0], k[1], k[2], k[3], k[4]);
}

std::string CategoryName(int cat) {
    static const char* names[] = {"High Card", "Pair", "Two Pair", "Three of a Kind", "Straight",
                                  "Flush", "Full House", "Four of a Kind", "Straight Flush"};
    if (cat < 0 || cat > 8) return "?";
    return names[cat];
}

std::string DescribeScore(uint32_t score) {
    int cat = Category(score);
    int a = (score >> 16) & 15, b = (score >> 12) & 15;
    char buf[96];
    switch (cat) {
    case 0: snprintf(buf, sizeof buf, "%s high", kRankNames[a]); break;
    case 1: snprintf(buf, sizeof buf, "Pair of %s", kRankPlural[a]); break;
    case 2: snprintf(buf, sizeof buf, "Two Pair, %s and %s", kRankPlural[a], kRankPlural[b]); break;
    case 3: snprintf(buf, sizeof buf, "Three %s", kRankPlural[a]); break;
    case 4: snprintf(buf, sizeof buf, "Straight, %s high", kRankNames[a]); break;
    case 5: snprintf(buf, sizeof buf, "Flush, %s high", kRankNames[a]); break;
    case 6: snprintf(buf, sizeof buf, "Full House, %s full of %s", kRankPlural[a], kRankPlural[b]); break;
    case 7: snprintf(buf, sizeof buf, "Four %s", kRankPlural[a]); break;
    case 8: snprintf(buf, sizeof buf, a == 12 ? "Royal Flush" : "Straight Flush, %s high", kRankNames[a]); break;
    default: snprintf(buf, sizeof buf, "?");
    }
    return buf;
}

// ---------------------------------------------------------------- equity

namespace {

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed) : s(seed ? seed : 0x9E3779B97F4A7C15ull) {}
    uint32_t Next() {
        s ^= s << 13; s ^= s >> 7; s ^= s << 17;
        return uint32_t(s >> 32);
    }
    int Below(int n) { return int((uint64_t(Next()) * uint32_t(n)) >> 32); }
};

uint32_t ScoreWith(const int hole[2], const int* board, int nb) {
    int cards[7];
    cards[0] = hole[0]; cards[1] = hole[1];
    for (int i = 0; i < nb; ++i) cards[2 + i] = board[i];
    return Evaluate(cards, 2 + nb);
}

// Share of the pot won by "me" (index 0) given full boards and hands.
double Showdown(const int me[2], const std::vector<std::array<int, 2>>& opps, const int* board, int nb) {
    uint32_t mine = ScoreWith(me, board, nb);
    int tied = 0;
    for (auto& o : opps) {
        int h[2] = {o[0], o[1]};
        uint32_t s = ScoreWith(h, board, nb);
        if (s > mine) return 0.0;
        if (s == mine) ++tied;
    }
    return 1.0 / (tied + 1);
}

} // namespace

std::string DescribeHand(const int hole[2], const std::vector<int>& board) {
    if (!IsCard(hole[0]) || !IsCard(hole[1])) return "";
    if (board.size() >= 3) return DescribeScore(ScoreWith(hole, board.data(), int(std::min<size_t>(board.size(), 5))));
    if (Rank(hole[0]) == Rank(hole[1])) return std::string("Pocket ") + kRankPlural[Rank(hole[0])];
    int hi = std::max(Rank(hole[0]), Rank(hole[1])), lo = std::min(Rank(hole[0]), Rank(hole[1]));
    return std::string(kRankNames[hi]) + "-" + kRankNames[lo] +
           (Suit(hole[0]) == Suit(hole[1]) ? " suited" : " offsuit");
}

Advice Advise(const int hole[2], const std::vector<int>& boardIn,
              const std::vector<Opponent>& opponents, int iterations, uint64_t seed) {
    Advice adv;
    if (!IsCard(hole[0]) || !IsCard(hole[1]) || hole[0] == hole[1]) return adv;

    std::vector<int> board;
    for (int c : boardIn) if (IsCard(c)) board.push_back(c);
    if (board.size() > 5) board.resize(5);

    bool used[52] = {};
    auto use = [&](int c) {
        if (!IsCard(c) || used[c]) return false;
        used[c] = true;
        return true;
    };
    if (!use(hole[0]) || !use(hole[1])) return adv;
    for (int c : board) if (!use(c)) return adv;   // duplicate card on board

    std::vector<std::array<int, 2>> known;
    int unknown = 0;
    for (auto& o : opponents) {
        if (IsCard(o.cards[0]) && IsCard(o.cards[1])) {
            if (!use(o.cards[0]) || !use(o.cards[1])) continue; // inconsistent read, ignore
            known.push_back({o.cards[0], o.cards[1]});
        } else {
            ++unknown;
        }
    }
    if (known.empty() && unknown == 0) unknown = 1;
    adv.knownOpponents = int(known.size());
    adv.unknownOpponents = unknown;

    std::vector<int> deck;
    for (int c = 0; c < 52; ++c) if (!used[c]) deck.push_back(c);

    const int nb = int(board.size());
    const int need = 5 - nb;
    int full[5];
    for (int i = 0; i < nb; ++i) full[i] = board[i];

    double total = 0.0;
    long long trials = 0;
    if (unknown == 0 && need <= 2) {
        adv.exact = true;
        const int n = int(deck.size());
        if (need == 0) {
            total = Showdown(hole, known, full, 5); trials = 1;
        } else if (need == 1) {
            for (int i = 0; i < n; ++i) { full[4] = deck[i]; total += Showdown(hole, known, full, 5); ++trials; }
        } else {
            for (int i = 0; i < n; ++i)
                for (int j = i + 1; j < n; ++j) {
                    full[3] = deck[i]; full[4] = deck[j];
                    total += Showdown(hole, known, full, 5); ++trials;
                }
        }
    } else {
        Rng rng(seed);
        std::vector<int> d(deck);
        std::vector<std::array<int, 2>> opps(known);
        opps.resize(known.size() + unknown);
        const int draw = need + 2 * unknown;
        if (draw > int(d.size())) return adv;
        if (iterations < 100) iterations = 100;
        for (int it = 0; it < iterations; ++it) {
            for (int i = 0; i < draw; ++i) {           // partial Fisher-Yates
                int j = i + rng.Below(int(d.size()) - i);
                std::swap(d[i], d[j]);
            }
            int p = 0;
            for (int i = 0; i < need; ++i) full[nb + i] = d[p++];
            for (int u = 0; u < unknown; ++u) {
                opps[known.size() + u][0] = d[p++];
                opps[known.size() + u][1] = d[p++];
            }
            total += Showdown(hole, opps, full, 5);
            ++trials;
        }
    }
    adv.equity = trials ? total / double(trials) : 0.0;
    adv.valid = true;

    adv.handName = DescribeHand(hole, board);

    // Action.
    const int nOpp = int(known.size()) + unknown;
    const double fair = 1.0 / (nOpp + 1);
    const double eq = adv.equity;
    if (eq >= 0.999) adv.action = "ALL IN - you cannot lose";
    else if (eq <= 0.001) adv.action = "FOLD - you cannot win";
    else if (eq >= std::max(0.75, fair + 0.35)) adv.action = "RAISE BIG / ALL IN";
    else if (eq >= fair + 0.15) adv.action = "RAISE";
    else if (eq >= fair) adv.action = "CALL / BET SMALL";
    else if (eq >= fair * 0.6) adv.action = "CHECK - call small bets only";
    else adv.action = "FOLD (check if it's free)";

    char buf[128];
    if (eq > 0.001 && eq < 0.999) {
        snprintf(buf, sizeof buf, "Call a bet up to %.2fx the pot (pot incl. their bet)", eq / (1.0 - eq));
        adv.detail = buf;
    }

    // Outs on the flop / turn.
    if (nb == 3 || nb == 4) {
        uint32_t mine = ScoreWith(hole, board.data(), nb);
        if (unknown == 0) {
            bool ahead = true;
            for (auto& o : known) {
                int h[2] = {o[0], o[1]};
                if (ScoreWith(h, board.data(), nb) >= mine) { ahead = false; break; }
            }
            adv.aheadNow = ahead;
            for (int x : deck) {
                int b[5];
                for (int i = 0; i < nb; ++i) b[i] = board[i];
                b[nb] = x;
                uint32_t m = ScoreWith(hole, b, nb + 1);
                bool winsWithX = true;
                for (auto& o : known) {
                    int h[2] = {o[0], o[1]};
                    if (ScoreWith(h, b, nb + 1) >= m) { winsWithX = false; break; }
                }
                if (ahead ? !winsWithX : winsWithX) adv.outs.push_back(x);
            }
            adv.outsLabel = ahead ? "Danger cards (they catch up)" : "Cards that put you ahead";
        } else {
            for (int x : deck) {
                int b[5];
                for (int i = 0; i < nb; ++i) b[i] = board[i];
                b[nb] = x;
                uint32_t m = ScoreWith(hole, b, nb + 1);
                uint32_t boardOnly = Evaluate(b, nb + 1);
                if (Category(m) > Category(mine) && Category(m) > Category(boardOnly)) adv.outs.push_back(x);
            }
            adv.outsLabel = "Cards that improve your hand";
        }
    }
    return adv;
}

// ---------------------------------------------------------------- rigging helpers

static int PreflopStrength(int a, int b) {
    int hi = std::max(Rank(a), Rank(b)), lo = std::min(Rank(a), Rank(b));
    int v = (hi == lo ? 1000 : 0) + hi * 13 + lo;
    if (Suit(a) == Suit(b)) v += 20;
    if (hi - lo <= 1) v += 10;
    return v;
}

static bool PickHole(const std::vector<int>& board, const std::vector<int>& blocked, int out[2], bool best) {
    bool bad[52] = {};
    for (int c : board) if (IsCard(c)) bad[c] = true;
    for (int c : blocked) if (IsCard(c)) bad[c] = true;
    std::vector<int> b;
    for (int c : board) if (IsCard(c)) b.push_back(c);
    const bool usePostflop = b.size() >= 3;
    bool found = false;
    long long bestVal = 0;
    for (int x = 0; x < 52; ++x) {
        if (bad[x]) continue;
        for (int y = x + 1; y < 52; ++y) {
            if (bad[y]) continue;
            long long v;
            if (usePostflop) {
                int h[2] = {x, y};
                v = ScoreWith(h, b.data(), int(b.size()));
            } else {
                v = PreflopStrength(x, y);
            }
            if (!best) v = -v;
            if (!found || v > bestVal) { found = true; bestVal = v; out[0] = x; out[1] = y; }
        }
    }
    return found;
}

bool BestRiggedHole(const std::vector<int>& board, const std::vector<int>& blocked, int out[2]) {
    return PickHole(board, blocked, out, true);
}

bool WorstHole(const std::vector<int>& board, const std::vector<int>& blocked, int out[2]) {
    return PickHole(board, blocked, out, false);
}

} // namespace poker
