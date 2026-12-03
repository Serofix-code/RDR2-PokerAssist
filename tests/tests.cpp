// Offline tests: hand evaluator, advisor, encodings, and the memory scanner
// against a fake poker table planted in this process's own memory.
#include "../src/cards.h"
#include "../src/scanner.h"
#include "../src/pokertable.h"
#include "../src/blackjack.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <random>

using namespace poker;

static int g_fail = 0, g_pass = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        if (cond) ++g_pass;                                                      \
        else { ++g_fail; printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } \
    } while (0)

static uint32_t Ev(const char* s) {
    int c[7], n = 0;
    for (const char* p = s; *p && n < 7;) {
        while (*p == ' ') ++p;
        if (!*p) break;
        c[n++] = ParseCard(std::string(p, 2));
        p += 2;
    }
    return Evaluate(c, n);
}

static void TestEvaluator() {
    printf("evaluator\n");
    CHECK(Category(Ev("As Ks Qs Js Ts 2d 3c")) == 8);
    CHECK(DescribeScore(Ev("As Ks Qs Js Ts 2d 3c")) == "Royal Flush");
    CHECK(Category(Ev("9h 9d 9s 9c 2d 3c 4h")) == 7);
    CHECK(Category(Ev("9h 9d 9s 2c 2d 3c 4h")) == 6);
    CHECK(Category(Ev("9h 9d 9s 2c 2d 2h 4h")) == 6);           // two trips -> full house
    CHECK(Ev("9h 9d 9s 2c 2d 2h 4h") > Ev("8h 8d 8s Ac Ad 2h 4h"));
    CHECK(Category(Ev("2h 7h 9h Jh Kh 2d 3c")) == 5);
    CHECK(Category(Ev("Ah 2d 3c 4s 5h 9d Kc")) == 4);           // wheel
    CHECK(Ev("2d 3c 4s 5h 6h 9d Kc") > Ev("Ah 2d 3c 4s 5h 9d Kc"));
    CHECK(Category(Ev("Qh Qd Qs 2c 5d 9c Kh")) == 3);
    CHECK(Category(Ev("Qh Qd 5s 5c 2d 9c Kh")) == 2);
    CHECK(Ev("Qh Qd 5s 5c 2d 9c Kh") > Ev("Qh Qd 5s 5c 2d 9c Jh")); // kicker
    CHECK(Category(Ev("Qh Qd 4s 5c 2d 9c Kh")) == 1);
    CHECK(Category(Ev("Qh Td 4s 5c 2d 9c Kh")) == 0);
    CHECK(Ev("Ah Kd 7s 5c 2d") > Ev("Ah Qd 7s 5c 2d"));
    CHECK(Category(Ev("Th 9h 8h 7h 6h 6d 6c")) == 8);           // straight flush beats trips
    CHECK(Category(Ev("Ah 5h 4h 3h 2h Kd Qc")) == 8);           // steel wheel
    CHECK(DescribeScore(Ev("Kh Kd 7s 7c 2d 9c 3h")) == "Two Pair, Kings and Sevens");
}

static void TestAdvisor() {
    printf("advisor\n");
    int aa[2] = {ParseCard("Ah"), ParseCard("As")};
    Opponent kk; kk.cards[0] = ParseCard("Kh"); kk.cards[1] = ParseCard("Ks");
    Advice a = Advise(aa, {}, {kk}, 40000, 12345);
    printf("  AA vs KK preflop: %.3f (expect ~0.82)\n", a.equity);
    CHECK(a.valid && std::fabs(a.equity - 0.82) < 0.02);

    Opponent unknown;
    Advice b = Advise(aa, {}, {unknown}, 40000, 777);
    printf("  AA vs random: %.3f (expect ~0.85)\n", b.equity);
    CHECK(std::fabs(b.equity - 0.85) < 0.02);
    CHECK(b.action.find("RAISE") != std::string::npos);

    // River, all known: exact.
    int me[2] = {ParseCard("Qc"), ParseCard("Jc")};
    Opponent o; o.cards[0] = ParseCard("Ad"); o.cards[1] = ParseCard("Ac");
    std::vector<int> board = {ParseCard("Kc"), ParseCard("Tc"), ParseCard("2c"), ParseCard("7h"), ParseCard("8d")};
    Advice c = Advise(me, board, {o}, 1000, 1);
    CHECK(c.exact && c.equity == 1.0);
    CHECK(c.action.find("cannot lose") != std::string::npos);

    // Flop, we're behind with a flush draw vs known overpair: outs must include the hearts.
    int fd[2] = {ParseCard("Ah"), ParseCard("5h")};
    Opponent kk2; kk2.cards[0] = ParseCard("Kd"); kk2.cards[1] = ParseCard("Kc");
    std::vector<int> flop = {ParseCard("9h"), ParseCard("2h"), ParseCard("Js")};
    Advice d = Advise(fd, flop, {kk2}, 1000, 1);
    printf("  Ah5h vs KdKc on 9h2hJs: %.3f, %zu outs (%s)\n", d.equity, d.outs.size(), d.outsLabel.c_str());
    CHECK(d.exact && !d.aheadNow);
    CHECK(d.outs.size() == 12);                          // 9 hearts + 3 aces
    CHECK(std::find(d.outs.begin(), d.outs.end(), ParseCard("Kh")) != d.outs.end()); // flush beats their set
    CHECK(d.equity > 0.30 && d.equity < 0.50);

    // Rigging: with a full board the rigged hand must beat every other hand.
    std::vector<int> rb = {ParseCard("Ks"), ParseCard("Kd"), ParseCard("7h"), ParseCard("7c"), ParseCard("2s")};
    int best[2];
    CHECK(BestRiggedHole(rb, {}, best));
    int hand[7] = {best[0], best[1], rb[0], rb[1], rb[2], rb[3], rb[4]};
    uint32_t bs = Evaluate(hand, 7);
    printf("  nuts on Ks Kd 7h 7c 2s: %s %s = %s\n", CardStr(best[0]).c_str(), CardStr(best[1]).c_str(),
           DescribeScore(bs).c_str());
    CHECK(Category(bs) == 7);                              // quad kings
    int worst[2];
    CHECK(WorstHole(rb, {best[0], best[1]}, worst));
    CHECK(worst[0] != best[0] && worst[1] != best[1]);
}

static void TestEncodings() {
    printf("encodings\n");
    bool ok = true;
    for (int e = 0; e < scan::kNumEncodings; ++e) {
        bool seen[scan::kMaxValue + 1] = {};
        for (int c = 0; c < 52; ++c) {
            int v = scan::Encode(c, e);
            if (v < 0 || v > scan::kMaxValue || seen[v] || scan::Decode(v, e) != c) ok = false;
            else seen[v] = true;
        }
    }
    CHECK(ok);
}

// ---------------------------------------------------------------- fake table
struct FakeTable {
    static constexpr int kSeats = 5, kMySeat = 2, kSeatStride = 0x40, kCardStride = 8;
    static constexpr size_t kBoardOff = 0x400;        // board array, from table base
    uint8_t* mem = nullptr;
    size_t size = 16u << 20;
    size_t tableOff = 0x9A3100;
    int enc;
    std::mt19937 rng{42};
    int cards[kSeats][2];
    int board[5];

    explicit FakeTable(int encoding) : enc(encoding) {
        mem = (uint8_t*)VirtualAlloc(nullptr, size, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
        Noise(size);
    }
    ~FakeTable() { VirtualFree(mem, 0, MEM_RELEASE); }
    // Nasty noise: half of all ints are small numbers 0..52, like real game memory.
    void Noise(size_t bytes) {
        for (size_t i = 0; i + 4 <= bytes; i += 4) {
            int32_t v = (rng() & 1) ? int32_t(rng() % 53) : int32_t(rng());
            memcpy(mem + i, &v, 4);
        }
    }
    uintptr_t SeatAddr(int seat) const { return uintptr_t(mem + tableOff + size_t(seat) * kSeatStride); }
    uintptr_t MyAddr() const { return SeatAddr(kMySeat); }
    void Put(uintptr_t a, int card) { int32_t v = scan::Encode(card, enc); memcpy((void*)a, &v, 4); }
    int Get(uintptr_t a) const { int32_t v; memcpy(&v, (void*)a, 4); return scan::Decode(v, enc); }
    void Deal(int boardCards) {
        Noise(size / 4);   // a quarter of memory changes between hands
        int deck[52];
        for (int i = 0; i < 52; ++i) deck[i] = i;
        std::shuffle(deck, deck + 52, rng);
        int p = 0;
        for (int s = 0; s < kSeats; ++s) {
            for (int k = 0; k < 2; ++k) {
                cards[s][k] = deck[p++];
                Put(SeatAddr(s) + size_t(k) * kCardStride, cards[s][k]);
            }
            int32_t junk = int32_t(rng() % 1000000);       // other per-seat fields
            memcpy((void*)(SeatAddr(s) + 16), &junk, 4);
        }
        for (int i = 0; i < 5; ++i) {
            board[i] = deck[p++];
            uintptr_t a = uintptr_t(mem + tableOff + kBoardOff + size_t(i) * kCardStride);
            if (i < boardCards) Put(a, board[i]);
            else { int32_t none = -1; memcpy((void*)a, &none, 4); }
        }
    }
};

static void WaitScan(scan::Scanner& s) {
    while (s.Busy()) Sleep(5);
    printf("    %s\n", s.Status().c_str());
}

// What the player does: scan one hand at a time until the menu says "identified".
static void CalibrateUntilSure(FakeTable& t, scan::Scanner& s, int maxHands) {
    for (int hand = 1; hand <= maxHands && !(s.Locked() && !s.EncodingAmbiguous()); ++hand) {
        t.Deal(0);
        s.StartScan(t.cards[FakeTable::kMySeat][0], t.cards[FakeTable::kMySeat][1]);
        WaitScan(s);
    }
}

static void TestScanner() {
    printf("scanner (fake table, hidden encoding %s)\n", scan::EncodingName(137).c_str());
    FakeTable t(137);
    scan::Scanner s;
    s.SetScanRange(uintptr_t(t.mem), uintptr_t(t.mem) + t.size);

    for (int hand = 1; hand <= 4 && !(s.Locked() && !s.EncodingAmbiguous()); ++hand) {
        t.Deal(3);
        CHECK(s.StartScan(t.cards[FakeTable::kMySeat][0], t.cards[FakeTable::kMySeat][1]));
        WaitScan(s);
    }
    CHECK(s.Locked());
    auto addrs = s.LockedAddresses();
    CHECK(!addrs.empty() && addrs[0] == t.MyAddr());
    scan::Layout L = s.GetLayout();
    CHECK(L.cardStride == FakeTable::kCardStride);
    printf("    learned encoding %s (ambiguous=%d)\n", scan::EncodingName(L.encoding).c_str(), (int)s.EncodingAmbiguous());

    // Structure guess for the other seats, after watching a few hands.
    s.ObserveHand();
    for (int hand = 0; hand < 2; ++hand) { t.Deal(3); s.ObserveHand(); }
    CHECK(s.HandsObserved() == 3);
    CHECK(s.GuessSeatStride());
    printf("    %s\n", s.Status().c_str());
    CHECK(s.GetLayout().seatStride == FakeTable::kSeatStride);

    // Teach one opponent (as if seen at showdown) and the flop.
    CHECK(s.LocateOpponent(t.cards[4][0], t.cards[4][1]) >= 1);
    CHECK(s.GetLayout().seatStride == FakeTable::kSeatStride && !s.GetLayout().seatStrideGuessed);
    CHECK(s.LocateBoard(t.board[0], t.board[1], t.board[2]));

    scan::State st = s.Read();
    CHECK(st.locked && st.mine[0] == t.cards[2][0] && st.mine[1] == t.cards[2][1]);
    CHECK(st.seats.size() == FakeTable::kSeats - 1);
    for (auto& seat : st.seats) {
        int idx = FakeTable::kMySeat + int(seat.offset / FakeTable::kSeatStride);
        CHECK(seat.cards[0] == t.cards[idx][0] && seat.cards[1] == t.cards[idx][1]);
    }
    CHECK(st.board.size() == 3 && st.board[0] == t.board[0] && st.board[2] == t.board[2]);

    // Next hand, river: everything read without re-teaching.
    t.Deal(5);
    st = s.Read();
    CHECK(st.mine[0] == t.cards[2][0] && st.board.size() == 5 && st.seats.size() == 4);

    // Rig: write the nuts, verify the fake table now holds them.
    std::vector<int> blocked;
    for (auto& seat : st.seats) { blocked.push_back(seat.cards[0]); blocked.push_back(seat.cards[1]); }
    int best[2];
    CHECK(BestRiggedHole(st.board, blocked, best));
    CHECK(s.WriteMyCards(best[0], best[1]) >= 1);
    CHECK(t.Get(t.MyAddr()) == best[0] && t.Get(t.MyAddr() + FakeTable::kCardStride) == best[1]);
    int worst[2];
    std::vector<int> blocked2 = blocked;
    blocked2.push_back(best[0]); blocked2.push_back(best[1]);
    CHECK(WorstHole(st.board, blocked2, worst));
    CHECK(s.WriteSeatCards(st.seats[0].offset, worst[0], worst[1]));
    int idx = FakeTable::kMySeat + int(st.seats[0].offset / FakeTable::kSeatStride);
    CHECK(t.Get(t.SeatAddr(idx)) == worst[0]);

    // A fresh session with the learned layout: should need only 2 hands.
    scan::Scanner s2;
    s2.SetScanRange(uintptr_t(t.mem), uintptr_t(t.mem) + t.size);
    scan::Layout known = s.GetLayout();
    s2.SetKnownLayout(known);
    for (int hand = 1; hand <= 2; ++hand) {
        t.Deal(0);
        s2.StartScan(t.cards[2][0], t.cards[2][1]);
        WaitScan(s2);
    }
    CHECK(s2.Locked() && s2.LockedAddresses()[0] == t.MyAddr());
}

static void TestWholeProcessScan() {
    printf("scanner (whole test process, no range limit)\n");
    FakeTable t(23);
    scan::Scanner s;
    CalibrateUntilSure(t, s, 6);
    CHECK(s.Locked() && !s.EncodingAmbiguous());
    auto a = s.LockedAddresses();
    printf("    %zu copies found. fake=%p t.cards=%p scanner=%p..%p\n", a.size(), (void*)t.MyAddr(),
           (void*)&t.cards[2][0], (void*)&s, (void*)((char*)&s + sizeof s));
    for (auto& e : s.Entries())
        printf("      %p stride %d enc %d\n", (void*)e.addr, e.stride, e.encoding);
    CHECK(std::find(a.begin(), a.end(), t.MyAddr()) != a.end());
    CHECK(s.Entries()[size_t(s.PrimaryIndex())].addr == t.MyAddr());   // 8-byte slot preferred
    // Rigging writes every copy, each in its own numbering.
    CHECK(s.WriteMyCards(ParseCard("As"), ParseCard("Ah")) == int(a.size()));
    CHECK(t.Get(t.MyAddr()) == ParseCard("As"));
    CHECK(*(volatile int*)&t.cards[2][0] == ParseCard("As"));   // the plain-int copy got rewritten too
}

// Without enough hands the seat guesser must refuse rather than guess wrong.
static void TestSeatGuessNeedsEvidence() {
    printf("scanner (seat guess on random noise only)\n");
    FakeTable t(5);
    scan::Scanner s;
    s.SetScanRange(uintptr_t(t.mem), uintptr_t(t.mem) + t.size);
    CalibrateUntilSure(t, s, 6);
    CHECK(s.Locked() && s.LockedAddresses()[0] == t.MyAddr());
    // Wipe the other seats with static noise: nothing should be "found".
    for (int seat = 0; seat < FakeTable::kSeats; ++seat)
        if (seat != FakeTable::kMySeat) { int32_t z = 999; memcpy((void*)t.SeatAddr(seat), &z, 4); }
    s.ObserveHand();
    for (int hand = 0; hand < 2; ++hand) {
        t.Deal(0);
        for (int seat = 0; seat < FakeTable::kSeats; ++seat)
            if (seat != FakeTable::kMySeat) { int32_t z = 999; memcpy((void*)t.SeatAddr(seat), &z, 4); }
        s.ObserveHand();
    }
    CHECK(!s.GuessSeatStride());
}

// Fake poker_sp stack laid out like build 1491.50.
// Fake bjack_sp stack: dealer + seat 0 (finished) + you at seat 1, dealt from `deck` in order.
struct FakeBj {
    std::vector<uint64_t> st = std::vector<uint64_t>(bj::kDeckCount + 8, 0);
    void Set(uint32_t slot, int v) { st[slot] = uint64_t(uint32_t(v)); }
    void Card(uint32_t slot, int c) {
        int64_t r, s; ptable::ToGame(c, r, s);
        Set(slot, int(r)); Set(slot + 1, int(s));
    }
    void Hand(uint32_t h, const std::vector<int>& cards) {
        Set(h, 11);
        for (int i = 0; i < 11; ++i) { Set(h + 1 + 2u * i, -1); Set(h + 2 + 2u * i, -1); }
        for (size_t i = 0; i < cards.size(); ++i) Card(h + 1 + 2u * uint32_t(i), cards[i]);
        Set(h + bj::kHandCount, int(cards.size()));
    }
    FakeBj(const std::vector<int>& deck, const std::vector<int>& dealer, const std::vector<int>& seat0,
           const std::vector<int>& mine) {
        using namespace bj;
        Set(kSeatsSize, kSeatCount); Set(kDeck, 52); Set(kDeckCount, 52); Set(kMySeat, 1);
        for (int i = 0; i < 52; ++i) Card(kDeckCards + 2u * uint32_t(i), deck[size_t(i)]);
        Set(kDeckCursor, int(dealer.size() + seat0.size() + mine.size()));
        Hand(kDealer, dealer);
        for (int s = 0; s < kSeatCount; ++s) {
            uint32_t b = kSeats + kSeatStride * uint32_t(s);
            Set(b + kSeatOccupied, s < 2 ? s : -1);
            if (s >= 2) continue;
            Set(b + kSeatBankroll, 1000);
            Set(b + kSeatBets - 1, 2); Set(b + kSeatBets, 100);
            Set(b + kSeatHands - 1, 2);
            Set(b + kSeatHandCount, 1);
            Set(b + kSeatCurrent, s == 0 ? 1 : 0);   // seat 0 is done, you are playing hand 0
            Hand(b + kSeatHands, s == 0 ? seat0 : mine);
        }
    }
};

static std::vector<int> Cards(const char* s) {
    std::vector<int> out;
    for (const char* p = s; *p; p += (p[2] ? 3 : 2)) out.push_back(ParseCard(std::string(p, 2)));
    return out;
}

static void TestBlackjack() {
    using namespace bj;
    CHECK(Score(Cards("Ah 6d")).value == 17 && Score(Cards("Ah 6d")).soft);
    CHECK(Score(Cards("Ah Ad 9c")).value == 21);
    CHECK(Score(Cards("Kh Qd 5c")).value == 25);
    CHECK(Score(Cards("Kh 7d")).value == 17 && !Score(Cards("Kh 7d")).soft);

    // Dealer Td (hole) 7h = 17. You Tc 6s = 16. Next card 5d: hit to 21 and win, as a double.
    auto build = [](const std::vector<int>& front) {
        std::vector<int> deck = front;
        for (int c = 0; c < 52; ++c)
            if (std::find(deck.begin(), deck.end(), c) == deck.end()) deck.push_back(c);
        return deck;
    };
    {
        auto dealer = Cards("Td 7h"), seat0 = Cards("9c 9h"), mine = Cards("Tc 6s");
        std::vector<int> front = dealer;
        front.insert(front.end(), seat0.begin(), seat0.end());
        front.insert(front.end(), mine.begin(), mine.end());
        front.push_back(ParseCard("5d"));
        FakeBj f(build(front), dealer, seat0, mine);
        Snapshot s = ReadStack(f.st.data(), uint32_t(f.st.size()));
        CHECK(s.layoutOk && s.myTurn && s.myHand == 0 && s.mySeat == 1);
        CHECK(s.dealer.size() == 2 && CardStr(s.dealer[0]) == "Td");
        CHECK(s.upcoming.size() == 52 - 6 && CardStr(s.upcoming[0]) == "5d");
        Plan p = BestPlay(s);
        CHECK(p.valid && p.outcome == 1 && p.hits == 1 && p.dbl && p.mine == 21 && p.dealer == 17 && p.exact);
    }
    // Before your turn: seat 0 (9c 4h = 13) still has to play and is guessed to draw 4d,
    // so the plan for you is the card after that (5d): double to 21.
    {
        auto dealer = Cards("Td 7h"), seat0 = Cards("9c 4h"), mine = Cards("Tc 6s");
        std::vector<int> front = dealer;
        front.insert(front.end(), seat0.begin(), seat0.end());
        front.insert(front.end(), mine.begin(), mine.end());
        front.push_back(ParseCard("4d"));
        front.push_back(ParseCard("5d"));
        FakeBj f(build(front), dealer, seat0, mine);
        f.Set(kSeats + kSeatCurrent, 0);                  // seat 0 is playing
        f.Set(kSeats + kSeatStride + kSeatCurrent, -1);   // you're waiting
        Snapshot s = ReadStack(f.st.data(), uint32_t(f.st.size()));
        CHECK(s.layoutOk && !s.myTurn && s.myHand == 0 && !s.myDone);
        Plan p = BestPlay(s);
        CHECK(p.valid && p.outcome == 1 && p.hits == 1 && p.mine == 21 && p.dealer == 17 && !p.exact);
        std::string note;
        CHECK(!RigStack(f.st.data(), uint32_t(f.st.size()), 1, 100, note));   // no rigging before your turn
        f.Set(kSeats + kSeatStride + kSeatCurrent, 1);    // your hand is done
        CHECK(ReadStack(f.st.data(), uint32_t(f.st.size())).myDone);
    }
    // Rigging: random deals, after F9 your best play must win and the deck must stay complete.
    int rigged = 0;
    for (int round = 0; round < 30; ++round) {
        std::vector<int> deck(52);
        for (int i = 0; i < 52; ++i) deck[size_t(i)] = i;
        std::mt19937 rng(777u + unsigned(round));
        std::shuffle(deck.begin(), deck.end(), rng);
        std::vector<int> dealer{deck[0], deck[1]}, seat0{deck[2], deck[3]}, mine{deck[4], deck[5]};
        FakeBj f(deck, dealer, seat0, mine);
        std::string note;
        bool ok = RigStack(f.st.data(), uint32_t(f.st.size()), 99u + uint64_t(round), 3000, note);
        Snapshot s = ReadStack(f.st.data(), uint32_t(f.st.size()));
        std::vector<int> all = s.upcoming;
        all.insert(all.end(), deck.begin(), deck.begin() + 6);
        std::sort(all.begin(), all.end());
        CHECK(all.size() == 52 && std::unique(all.begin(), all.end()) == all.end());
        if (ok) {
            ++rigged;
            CHECK(BestPlay(s).outcome == 1);
        }
    }
    printf("  blackjack rig worked in %d/30 random deals\n", rigged);
    CHECK(rigged >= 27);
}

static void TestPokerTable() {
    using namespace ptable;
    CHECK(Joaat("poker_sp") == Joaat("POKER_SP"));
    CHECK(CardStr(FromGame(14, 0)) == "Ah");
    CHECK(CardStr(FromGame(2, 1)) == "2d");
    CHECK(CardStr(FromGame(13, 2)) == "Ks");
    CHECK(CardStr(FromGame(10, 3)) == "Tc");
    CHECK(FromGame(-1, -1) == NO_CARD && FromGame(15, 0) == NO_CARD);

    for (int round = 0; round < 20; ++round) {
        std::vector<uint64_t> st(kMinStack + 16, 0);
        auto set = [&](uint32_t slot, int v) { st[slot] = uint64_t(uint32_t(v)); };
        set(kBoardSize, 11); set(kSeatsSize, 6); set(kDeckSize, 52);
        std::vector<int> deck(52);
        for (int i = 0; i < 52; ++i) deck[size_t(i)] = i;
        std::mt19937 rng(1234u + unsigned(round));
        std::shuffle(deck.begin(), deck.end(), rng);
        for (int i = 0; i < 52; ++i) {
            int64_t r, s; ToGame(deck[size_t(i)], r, s);
            set(kDeckCards + uint32_t(i) * 2, int(r)); set(kDeckCards + uint32_t(i) * 2 + 1, int(s));
        }
        for (int i = 0; i < 11; ++i) set(kBoardCards + uint32_t(i), -1);
        const int mySeat = 1, players = 4;
        set(kMySeat, mySeat);
        int cursor = 0;
        for (int seat = 0; seat < 6; ++seat) {
            uint32_t base = kSeats + uint32_t(seat) * kSeatStride;
            bool sitting = seat < players;
            set(base, sitting ? 1 : -1);
            set(base + kSeatState, sitting ? 0 : -1);
            for (int c = 0; c < 2; ++c) {
                uint32_t slot = base + kSeatCards + uint32_t(c) * 2;
                if (!sitting) { set(slot, -1); set(slot + 1, -1); continue; }
                st[slot] = st[kDeckCards + uint32_t(cursor) * 2];
                st[slot + 1] = st[kDeckCards + uint32_t(cursor) * 2 + 1];
                ++cursor;
            }
        }
        set(kDeckCursor, cursor);
        const bool flop = round % 2 == 1;   // odd rounds: flop already out
        if (flop) {
            for (int i = 0; i < 3; ++i) {
                st[kBoardCards + uint32_t(i) * 2] = st[kDeckCards + uint32_t(cursor) * 2];
                st[kBoardCards + uint32_t(i) * 2 + 1] = st[kDeckCards + uint32_t(cursor) * 2 + 1];
                ++cursor;
            }
            set(kDeckCursor, cursor);
            set(kBoardReveal, 3);
        }

        Snapshot s = ReadStack(st.data(), uint32_t(st.size()));
        CHECK(s.layoutOk);
        CHECK(s.mine[0] == deck[2] && s.mine[1] == deck[3]);
        CHECK(s.opponents.size() == 3);
        CHECK(s.board.size() == (flop ? 3u : 0u));
        CHECK(s.finalBoard.size() == 5 && s.finalBoard.back() == deck[size_t(players * 2 + 4)]);

        std::string note;
        bool ok = RigStack(st.data(), uint32_t(st.size()), 99u + unsigned(round), 4000, note);
        Snapshot after = ReadStack(st.data(), uint32_t(st.size()));
        std::vector<int> seen;
        for (int i = 0; i < 52; ++i) seen.push_back(FromGame(int32_t(st[kDeckCards + uint32_t(i) * 2]),
                                                              int32_t(st[kDeckCards + uint32_t(i) * 2 + 1])));
        std::sort(seen.begin(), seen.end());
        bool perm = true;
        for (int i = 0; i < 52; ++i) perm = perm && seen[size_t(i)] == i;
        CHECK(perm);                                   // still one full deck
        CHECK(after.board == s.board);                 // dealt cards untouched
        CHECK(after.mine[0] == s.mine[0] && after.mine[1] == s.mine[1]);
        if (ok) {
            auto score = [&](const int h[2]) {
                int c[7] = {h[0], h[1]};
                for (int i = 0; i < 5; ++i) c[2 + i] = after.finalBoard[size_t(i)];
                return Evaluate(c, 7);
            };
            bool win = true;
            for (auto& o : after.opponents) win = win && score(o.cards) < score(after.mine);
            CHECK(win);
        } else {
            printf("  (round %d: no rig - %s)\n", round, note.c_str());
        }
    }
    // Wrong build: refuse.
    std::vector<uint64_t> bad(kMinStack + 16, 0);
    CHECK(!ReadStack(bad.data(), uint32_t(bad.size())).layoutOk);
    std::string note;
    CHECK(!RigStack(bad.data(), uint32_t(bad.size()), 1, 100, note));
}

int main() {
    TestPokerTable();
    printf("blackjack\n");
    TestBlackjack();
    TestEvaluator();
    TestAdvisor();
    TestEncodings();
    TestScanner();
    TestWholeProcessScan();
    TestSeatGuessNeedsEvidence();
    printf("\n%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
