// blackjack.cpp - see blackjack.h.
#include "blackjack.h"
#include "cards.h"
#include "pokertable.h"

#include <algorithm>
#include <random>

namespace bj {

static int I32(const uint64_t* st, uint32_t slot) { return int32_t(uint32_t(st[slot])); }

Total Score(const std::vector<int>& cards) {
    Total t;
    int aces = 0;
    for (int c : cards) {
        int r = poker::Rank(c) + 2;          // 2..14
        if (r == 14) { t.value += 11; ++aces; }
        else t.value += std::min(r, 10);
    }
    while (t.value > 21 && aces) { t.value -= 10; --aces; }
    t.soft = aces > 0;
    return t;
}

std::string Describe(const std::vector<int>& cards) {
    if (cards.empty()) return "-";
    return poker::CardsStr(cards) + "  (" + std::to_string(Score(cards).value) + ")";
}

static std::vector<int> ReadHand(const uint64_t* st, uint32_t hand) {
    std::vector<int> out;
    int n = std::clamp(I32(st, hand + kHandCount), 0, 11);
    for (int i = 0; i < n; ++i) {
        int c = ptable::FromGame(I32(st, hand + kHandCards + 2u * i), I32(st, hand + kHandCards + 2u * i + 1));
        if (c < 0) break;
        out.push_back(c);
    }
    return out;
}

Snapshot ReadStack(const uint64_t* st, uint32_t slots) {
    Snapshot s;
    s.atTable = true;
    if (slots <= kDeckCount) { s.problem = "script too small (game version?)"; return s; }
    if (I32(st, kDealer) != 11 || I32(st, kSeatsSize) != kSeatCount || I32(st, kDeck) != 52) {
        s.problem = "unexpected table layout (game version?)";
        return s;
    }
    s.layoutOk = true;
    s.mySeat = I32(st, kMySeat);
    s.dealer = ReadHand(st, kDealer);
    for (int i = 0; i < kSeatCount; ++i) {
        uint32_t b = kSeats + kSeatStride * uint32_t(i);
        Seat& seat = s.seats[i];
        seat.occupied = I32(st, b + kSeatOccupied) != -1;
        if (!seat.occupied) continue;
        seat.current = I32(st, b + kSeatCurrent);
        seat.bankroll = I32(st, b + kSeatBankroll);
        int hands = std::clamp(I32(st, b + kSeatHandCount), 0, 2);
        for (int h = 0; h < hands; ++h) {
            seat.hands.push_back(ReadHand(st, b + kSeatHands + kHandStride * uint32_t(h)));
            seat.bets.push_back(I32(st, b + kSeatBets + uint32_t(h)));
        }
    }
    s.cursor = I32(st, kDeckCursor);
    int count = std::clamp(I32(st, kDeckCount), 0, 52);
    if (s.cursor >= 0 && s.cursor <= count)
        for (int i = s.cursor; i < count; ++i) {
            int c = ptable::FromGame(I32(st, kDeckCards + 2u * i), I32(st, kDeckCards + 2u * i + 1));
            if (c < 0) break;
            s.upcoming.push_back(c);
        }
    if (s.mySeat >= 0 && s.mySeat < kSeatCount && s.dealer.size() >= 2) {
        const Seat& me = s.seats[s.mySeat];
        if (me.occupied && me.current >= 0 && me.current < int(me.hands.size()) && me.hands[size_t(me.current)].size() >= 2) {
            s.myTurn = true;
            s.myHand = me.current;
        } else if (me.occupied && me.current < 0 && !me.hands.empty() && me.hands[0].size() >= 2) {
            s.myHand = 0;   // dealt in, players ahead of you still to go
        } else if (me.occupied && !me.hands.empty() && me.current >= int(me.hands.size())) {
            s.myDone = true;
        }
    }
    return s;
}

// Draw from `deck` at `pos` until the hand reaches 17 (the dealer stands on all 17s;
// other players are assumed to play the same way).
static void DrawTo17(std::vector<int>& hand, const std::vector<int>& deck, size_t& pos) {
    while (Score(hand).value < 17 && pos < deck.size()) hand.push_back(deck[pos++]);
}

static Plan Simulate(const Snapshot& s, int hits) {
    Plan p;
    const Seat& me = s.seats[s.mySeat];
    std::vector<int> mine = me.hands[size_t(s.myHand)];
    size_t pos = 0;
    if (!s.myTurn) {
        // Not your turn yet: the seats ahead of you draw first (guessed as "hit below 17").
        for (int i = 0; i < s.mySeat; ++i) {
            const Seat& o = s.seats[i];
            if (!o.occupied || o.hands.empty() || o.current >= int(o.hands.size())) continue;
            for (size_t h = size_t(std::max(o.current, 0)); h < o.hands.size(); ++h) {
                std::vector<int> other = o.hands[h];
                if (other.size() < 2) continue;
                DrawTo17(other, s.upcoming, pos);
                p.exact = false;
            }
        }
    }
    for (int i = 0; i < hits; ++i) {
        if (pos >= s.upcoming.size()) return p;
        mine.push_back(s.upcoming[pos++]);
    }
    p.valid = true;
    p.hits = hits;
    p.mine = Score(mine).value;
    // Everyone who still has to play before the dealer: your other split hand, then later seats.
    for (size_t h = size_t(s.myHand) + 1; h < me.hands.size(); ++h) {
        std::vector<int> other = me.hands[h];
        DrawTo17(other, s.upcoming, pos);
        p.exact = false;
    }
    for (int i = s.mySeat + 1; i < kSeatCount; ++i) {
        const Seat& o = s.seats[i];
        if (!o.occupied || o.hands.empty() || o.current >= int(o.hands.size())) continue;
        for (size_t h = size_t(std::max(o.current, 0)); h < o.hands.size(); ++h) {
            std::vector<int> other = o.hands[h];
            if (other.size() < 2) continue;
            DrawTo17(other, s.upcoming, pos);
            p.exact = false;
        }
    }
    std::vector<int> dealer = s.dealer;
    DrawTo17(dealer, s.upcoming, pos);
    p.dealer = Score(dealer).value;
    if (p.mine > 21) p.outcome = -1;
    else if (p.dealer > 21 || p.mine > p.dealer) p.outcome = 1;
    else if (p.mine == p.dealer) p.outcome = 0;
    else p.outcome = -1;
    return p;
}

Plan BestPlay(const Snapshot& s) {
    Plan best;
    if (s.myHand < 0) return best;
    for (int k = 0; k <= 6; ++k) {
        Plan p = Simulate(s, k);
        if (!p.valid) break;
        if (!best.valid || p.outcome > best.outcome) best = p;
        if (p.mine > 21 || best.outcome == 1) break;
    }
    if (best.valid && best.outcome == 1 && best.hits == 1) {
        const Seat& me = s.seats[s.mySeat];
        size_t h = size_t(s.myHand);
        bool twoCards = me.hands[h].size() == 2;
        bool afford = h < me.bets.size() && me.bets[h] > 0 && me.bankroll >= me.bets[h];
        best.dbl = twoCards && afford;
    }
    return best;
}

bool RigStack(uint64_t* st, uint32_t slots, uint64_t seed, int tries, std::string& note) {
    Snapshot s = ReadStack(st, slots);
    if (!s.layoutOk) { note = s.problem; return false; }
    if (!s.myTurn) { note = "wait until it's your turn"; return false; }
    Plan now = BestPlay(s);
    if (now.valid && now.outcome == 1) { note = "already winning, nothing to change"; return true; }
    const int n = int(s.upcoming.size());
    if (n < 4) { note = "not enough cards left"; return false; }

    std::mt19937_64 rng(seed);
    std::vector<int> order(size_t(n), 0);
    std::vector<int> bestOrder;
    int bestScore = -1;
    Plan bestPlan;
    for (int t = 0; t < tries; ++t) {
        for (int i = 0; i < n; ++i) order[size_t(i)] = i;
        int span = std::min(n, 12);   // only the next few cards matter
        for (int i = 0; i < span; ++i) std::swap(order[size_t(i)], order[size_t(i) + rng() % size_t(n - i)]);
        Snapshot trial = s;
        for (int i = 0; i < n; ++i) trial.upcoming[size_t(i)] = s.upcoming[size_t(order[size_t(i)])];
        Plan p = BestPlay(trial);
        if (!p.valid || p.outcome != 1) continue;
        // Prefer: double, then 21, then fewer cards.
        int score = (p.dbl ? 100 : 0) + p.mine * 2 - p.hits;
        if (score > bestScore) { bestScore = score; bestOrder = order; bestPlan = p; }
    }
    if (bestOrder.empty()) { note = "no winning order found"; return false; }

    // Apply as raw slot swaps (rank and suit slots move together).
    std::vector<uint64_t> raw(size_t(n) * 2);
    for (int i = 0; i < n; ++i) {
        uint32_t src = kDeckCards + 2u * uint32_t(s.cursor + bestOrder[size_t(i)]);
        raw[size_t(i) * 2] = st[src];
        raw[size_t(i) * 2 + 1] = st[src + 1];
    }
    for (int i = 0; i < n; ++i) {
        uint32_t dst = kDeckCards + 2u * uint32_t(s.cursor + i);
        st[dst] = raw[size_t(i) * 2];
        st[dst + 1] = raw[size_t(i) * 2 + 1];
    }
    if (bestPlan.hits == 0) note = "stand on " + std::to_string(bestPlan.mine);
    else note = std::string(bestPlan.dbl ? "double" : bestPlan.hits == 1 ? "hit" : "hit " + std::to_string(bestPlan.hits) + "x") +
                " to " + std::to_string(bestPlan.mine);
    note += bestPlan.dealer > 21 ? ", dealer busts" : ", dealer ends on " + std::to_string(bestPlan.dealer);
    return true;
}

} // namespace bj
