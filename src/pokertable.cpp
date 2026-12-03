// pokertable.cpp - see pokertable.h.
#include "pokertable.h"
#include "cards.h"
#include <windows.h>
#include <algorithm>
#include <random>

namespace ptable {

uint32_t Joaat(const char* s) {
    uint32_t h = 0;
    for (; *s; ++s) {
        char c = *s;
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        h += uint8_t(c);
        h += h << 10;
        h ^= h >> 6;
    }
    h += h << 3;
    h ^= h >> 11;
    h += h << 15;
    return h;
}

// game suit 0=H 1=D 2=S 3=C  ->  poker suit 0=c 1=d 2=h 3=s
static const int kSuitToPoker[4] = {2, 1, 3, 0};
static const int kSuitToGame[4] = {3, 1, 0, 2};

int FromGame(int64_t rank, int64_t suit) {
    int r = int(int32_t(rank)), s = int(int32_t(suit));
    if (r < 2 || r > 14 || s < 0 || s > 3) return -1;
    return poker::MakeCard(r - 2, kSuitToPoker[s]);
}

void ToGame(int card, int64_t& rank, int64_t& suit) {
    rank = poker::Rank(card) + 2;
    suit = kSuitToGame[poker::Suit(card)];
}

static int I32(const uint64_t* st, uint32_t slot) { return int(int32_t(uint32_t(st[slot]))); }
static int CardAt(const uint64_t* st, uint32_t slot) { return FromGame(I32(st, slot), I32(st, slot + 1)); }

Snapshot ReadStack(const uint64_t* st, uint32_t slots) {
    Snapshot s;
    s.atTable = st != nullptr;
    if (!st) return s;
    if (slots < kMinStack) { s.problem = "poker script is smaller than expected"; return s; }
    if (I32(st, kBoardSize) != 11 || I32(st, kSeatsSize) != 6 || I32(st, kDeckSize) != 52) {
        s.problem = "poker script layout doesn't match game build 1491.50";
        return s;
    }
    s.layoutOk = true;
    s.mySeat = I32(st, kMySeat);
    for (int seat = 0; seat < kSeatCount; ++seat) {
        uint32_t base = kSeats + uint32_t(seat) * kSeatStride;
        SeatInfo si;
        si.seat = seat;
        si.state = I32(st, base + kSeatState);
        si.cards[0] = CardAt(st, base + kSeatCards);
        si.cards[1] = CardAt(st, base + kSeatCards + 2);
        bool occupied = I32(st, base) != -1 && si.state != -1;
        if (seat == s.mySeat) {
            s.mine[0] = si.cards[0];
            s.mine[1] = si.cards[1];
        } else if (occupied) {
            s.opponents.push_back(si);
        }
    }
    int reveal = std::clamp(I32(st, kBoardReveal), 0, 5);
    for (int i = 0; i < reveal; ++i) {
        int c = CardAt(st, kBoardCards + uint32_t(i) * 2);
        if (c < 0) break;
        s.board.push_back(c);
    }
    s.cursor = I32(st, kDeckCursor);
    s.finalBoard = s.board;
    if (s.cursor >= 0) {
        for (int i = 0; s.finalBoard.size() < 5 && s.cursor + i < 52; ++i) {
            int c = CardAt(st, kDeckCards + uint32_t(s.cursor + i) * 2);
            if (c < 0) break;
            s.finalBoard.push_back(c);
        }
    }
    if (s.finalBoard.size() != 5) s.finalBoard.clear();
    return s;
}

static uint32_t Score(const int hole[2], const std::vector<int>& board) {
    int seven[7] = {hole[0], hole[1]};
    for (size_t i = 0; i < board.size(); ++i) seven[2 + i] = board[i];
    return poker::Evaluate(seven, int(2 + board.size()));
}

bool RigStack(uint64_t* st, uint32_t slots, uint64_t seed, int tries, std::string& note) {
    Snapshot s = ReadStack(st, slots);
    if (!s.layoutOk) { note = s.problem.empty() ? "not at a poker table" : s.problem; return false; }
    if (s.mine[0] < 0 || s.mine[1] < 0) { note = "no cards dealt to you yet"; return false; }
    std::vector<SeatInfo> live;
    for (auto& o : s.opponents) {
        if (o.state == 1) continue;   // folded
        if (o.cards[0] < 0 || o.cards[1] < 0) continue;   // sitting out (callers wait for the deal to settle)
        live.push_back(o);
    }
    const int need = 5 - int(s.board.size());
    if (need <= 0) { note = "the river is already out"; return false; }
    if (s.cursor < 0 || s.cursor + need > 52) { note = "deck position looks wrong"; return false; }

    auto wins = [&](const std::vector<int>& board) {
        uint32_t me = Score(s.mine, board);
        for (auto& o : live) if (Score(o.cards, board) >= me) return false;
        return true;
    };
    if (s.finalBoard.size() == 5 && wins(s.finalBoard)) { note = "you already win this hand"; return true; }

    // Undealt cards: deck positions cursor..51.
    std::vector<int> pool;
    for (int p = s.cursor; p < 52; ++p) pool.push_back(CardAt(st, kDeckCards + uint32_t(p) * 2));
    for (int c : pool) if (c < 0) { note = "deck holds an unreadable card"; return false; }

    std::mt19937_64 rng(seed);
    std::vector<int> best;
    uint32_t bestScore = 0;
    std::vector<int> pick(static_cast<size_t>(need));
    std::vector<int> idx(pool.size());
    for (int t = 0; t < tries; ++t) {
        for (size_t i = 0; i < idx.size(); ++i) idx[i] = int(i);
        for (int j = 0; j < need; ++j) {   // partial Fisher-Yates
            std::uniform_int_distribution<size_t> d(size_t(j), idx.size() - 1);
            std::swap(idx[size_t(j)], idx[d(rng)]);
            pick[size_t(j)] = pool[size_t(idx[size_t(j)])];
        }
        std::vector<int> board = s.board;
        board.insert(board.end(), pick.begin(), pick.end());
        if (!wins(board)) continue;
        uint32_t me = Score(s.mine, board);
        if (best.empty() || me > bestScore) { best = pick; bestScore = me; }
    }
    if (best.empty()) { note = "no winning board found in the remaining deck"; return false; }

    // Swap each chosen card into the next deal position (both slots, raw 8 bytes).
    for (int j = 0; j < need; ++j) {
        uint32_t p = uint32_t(s.cursor + j);
        uint32_t q = p;
        for (uint32_t k = p; k < 52; ++k)
            if (CardAt(st, kDeckCards + k * 2) == best[size_t(j)]) { q = k; break; }
        if (q == p) continue;
        std::swap(st[kDeckCards + p * 2], st[kDeckCards + q * 2]);
        std::swap(st[kDeckCards + p * 2 + 1], st[kDeckCards + q * 2 + 1]);
    }
    std::vector<int> fin = s.board;
    fin.insert(fin.end(), best.begin(), best.end());
    note = "board will be " + poker::CardsStr(fin) + ", giving you " + poker::DescribeScore(bestScore);
    return true;
}

// ---------------------------------------------------------------- live game

static bool SafeCopy(void* dst, const void* src, size_t n) {
    __try {
        memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// HorseMenu's "ScriptThreads" signature: lea rcx,[rip+X] -> rage::atArray<scrThread*>.
static const int kPat[] = {0x48, 0x8D, 0x0D, -1, -1, -1, -1, 0xE8, -1, -1, -1, -1, 0xEB, 0x0B, 0x8B, 0x0D};

static uintptr_t ScanRange(const uint8_t* p, size_t len) {
    const size_t n = sizeof kPat / sizeof kPat[0];
    __try {
        for (size_t off = 0; off + n <= len; ++off) {
            size_t k = 0;
            while (k < n && (kPat[k] < 0 || p[off + k] == kPat[k])) ++k;
            if (k == n) {
                int32_t disp;
                memcpy(&disp, p + off + 3, 4);
                return uintptr_t(p + off + 7 + disp);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
    return 0;
}

static uintptr_t FindThreadArray() {
    auto base = reinterpret_cast<uint8_t*>(GetModuleHandleA(nullptr));
    auto dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        if (uintptr_t r = ScanRange(base + sec->VirtualAddress, sec->Misc.VirtualSize)) return r;
    }
    return 0;
}

uint64_t* FindPokerStack(uint32_t& slots, std::string& error) {
    static const uint32_t hash = Joaat("poker_sp");
    return FindScriptStack(hash, slots, error);
}

uint64_t* FindScriptStack(uint32_t hash, uint32_t& slots, std::string& error) {
    static uintptr_t arr = 0;
    static DWORD nextTry = 0;
    slots = 0;
    if (!arr) {
        if (GetTickCount() < nextTry) { error = "script list not found"; return nullptr; }
        nextTry = GetTickCount() + 5000;
        arr = FindThreadArray();
        if (!arr) { error = "script list not found (game version?)"; return nullptr; }
    }
    struct { uintptr_t data; uint16_t size, count; } a{};
    if (!SafeCopy(&a, reinterpret_cast<void*>(arr), sizeof a) || !a.data || a.size > 4096) {
        error = "script list unreadable";
        return nullptr;
    }
    for (uint16_t i = 0; i < a.size; ++i) {
        uintptr_t th = 0;
        if (!SafeCopy(&th, reinterpret_cast<void*>(a.data + i * 8u), 8) || !th) continue;
        uint32_t id = 0, h = 0, stackSize = 0;
        uintptr_t stack = 0;
        if (!SafeCopy(&id, reinterpret_cast<void*>(th + 0x08), 4) ||
            !SafeCopy(&h, reinterpret_cast<void*>(th + 0x0C), 4) ||
            !SafeCopy(&stackSize, reinterpret_cast<void*>(th + 0x58), 4) ||
            !SafeCopy(&stack, reinterpret_cast<void*>(th + 0x6B8), 8))
            continue;
        if (id && h == hash && stack) {
            uint64_t probe;
            if (!SafeCopy(&probe, reinterpret_cast<void*>(stack + uintptr_t(stackSize ? stackSize - 1 : 0) * 8), 8)) {
                error = "script stack unreadable";
                return nullptr;
            }
            slots = stackSize;
            error.clear();
            return reinterpret_cast<uint64_t*>(stack);
        }
    }
    error.clear();   // the script simply isn't running
    return nullptr;
}

} // namespace ptable
