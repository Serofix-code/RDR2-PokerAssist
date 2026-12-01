// scanner.h - finds the poker card data in the game's memory by calibration.
//
// Nobody has published where Story Mode poker keeps its cards, so instead of
// hard-coding an address this works like Cheat Engine:
//   1. You tell it your two hole cards, it scans every writable page for two
//      small ints next to each other that could be those cards under any of 192
//      plausible card numbering schemes ("encodings").
//   2. Next hand you tell it the new cards, it re-checks only the survivors.
//   3. After 2-3 hands only real copies of your hand are left.
// Opponents and the board are then found near that address, either guessed
// from structure (seats sit next to each other and change every hand) or
// taught by entering cards you can see (showdown / flop).
//
// Pure Win32, no game dependencies, so it is unit tested against fake memory.
#pragma once
#include <windows.h>
#include <atomic>
#include <bitset>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace scan {

constexpr int kNumEncodings = 192;
constexpr int kMaxValue = 52;           // largest encoded value (51 + base 1)
using Mask = std::bitset<kNumEncodings>;

int Encode(int card, int encoding);     // card 0..51 -> stored value
int Decode(int value, int encoding);    // stored value -> card, or -1
std::string EncodingName(int encoding);

struct Seat {
    intptr_t offset = 0;                // bytes from your hand's address
    int cards[2] = {-1, -1};
};

struct State {
    bool locked = false;
    int mine[2] = {-1, -1};
    std::vector<Seat> seats;            // only seats that currently hold valid cards
    std::vector<int> board;             // 0 or 3..5 cards
    bool boardLocated = false;
};

struct Layout {
    int encoding = -1;                  // -1 = unknown
    int cardStride = 0;                 // bytes between your 1st and 2nd card
    int seatStride = 0;                 // bytes between seats, 0 = unknown
    bool seatStrideGuessed = false;
};

struct LockedEntry {                    // one copy of your hand in memory
    uintptr_t addr = 0;
    int stride = 0;
    int encoding = -1;
    bool ambiguous = false;
};

class Scanner {
public:
    Scanner();
    ~Scanner();

    // ---- configuration (call before scanning)
    void SetStrides(const std::vector<int>& strides);   // candidate card strides, default {4, 8}
    void SetMaxRegionBytes(uint64_t bytes);              // skip huge regions, 0 = no limit
    void SetCandidateCap(size_t cap);                    // first-scan safety cap
    void SetScanRange(uintptr_t lo, uintptr_t hi);       // tests: limit scanning to a range
    void SetKnownLayout(const Layout& layout);           // from the ini of an earlier session
    void AddExcludeRange(uintptr_t lo, uintptr_t hi);    // e.g. our own script stack

    // ---- calibration
    bool StartScan(int card1, int card2);   // async; false if a scan is already running
    void Cancel();
    void Reset();                           // forget addresses (keeps a learned layout)
    void ForgetEverything();                // also forgets the layout
    bool Busy() const { return busy_.load(); }
    bool Locked() const;
    size_t CandidateCount() const;
    int ScansDone() const;
    std::string Status() const;
    Layout GetLayout() const;
    bool LayoutConfirmed() const;           // encoding unambiguous (safe to save)
    bool EncodingAmbiguous() const;
    std::vector<uintptr_t> LockedAddresses() const;
    std::vector<LockedEntry> Entries() const;
    int PrimaryIndex() const;
    void CyclePrimary();                    // use the next copy for reading

    // ---- structure learning, needs Locked()
    void ObserveHand();                     // call once per new hand; feeds GuessSeatStride
    int HandsObserved() const;
    bool GuessSeatStride();                 // from structure
    int LocateOpponent(int card1, int card2);   // matches found; sets seat stride
    bool LocateBoard(int f1, int f2, int f3);   // from the three flop cards

    // ---- reading / writing, needs Locked()
    State Read() const;
    int WriteMyCards(int card1, int card2);                  // returns copies written
    bool WriteSeatCards(intptr_t offset, int card1, int card2);

private:
    struct Cand { uintptr_t addr; uint8_t stride; Mask mask; };
    struct Snap {                           // memory window around your hand at one hand
        int mine[2];
        std::vector<uint8_t> bytes;
        std::vector<uint8_t> chunkOk;
        bool Get(intptr_t off, int32_t& v) const;
    };

    void Worker(int card1, int card2);
    void FullScan(int card1, int card2);
    void Narrow(int card1, int card2);
    void UpdateLock();
    static void BuildTable(int card1, int card2, const Mask& allowed, std::vector<Mask>& table); // 53*53
    Mask AllowedEncodings() const;
    std::vector<int> ActiveStrides() const;
    bool Primary(uintptr_t& a, int& enc, int& s) const;     // caller holds mu_
    static bool TakeSnap(uintptr_t a, int enc, int s, Snap& out);
    static std::vector<intptr_t> ConfirmedSeats(intptr_t S, const std::vector<Snap>& snaps, int enc, int s);
    static int SeatScore(intptr_t S, const std::vector<Snap>& snaps, int enc, int s) {
        return int(ConfirmedSeats(S, snaps, enc, s).size());
    }
    void SetStatus(const std::string& s);

    mutable std::mutex mu_;
    std::thread worker_;
    std::atomic<bool> busy_{false};
    std::atomic<bool> cancel_{false};

    // config
    std::vector<int> strides_{4, 8};
    uint64_t maxRegion_ = 0;
    size_t cap_ = 32u * 1000u * 1000u;
    uintptr_t rangeLo_ = 0, rangeHi_ = 0;
    std::vector<std::pair<uintptr_t, uintptr_t>> excludes_;

    // calibration state
    int scans_ = 0;
    int firstCards_[2] = {-1, -1};
    std::vector<int> firstStrides_;
    Mask firstAllowed_;
    std::vector<uint64_t> packed_;        // after the first scan (compact)
    std::vector<Cand> cands_;             // after the second+ scan

    // lock
    bool locked_ = false;
    bool ambiguous_ = false;
    std::vector<LockedEntry> entries_;
    size_t primary_ = 0;
    Layout layout_;
    bool layoutFromIni_ = false;
    std::vector<intptr_t> taughtOffsets_;
    std::vector<intptr_t> seatOffsets_;   // seats confirmed at the current seat stride
    std::vector<Snap> snaps_;
    bool boardLocated_ = false;
    intptr_t boardOffset_ = 0;
    int boardStride_ = 4;

    std::string status_ = "Not calibrated. Sit at a table, enter your 2 cards, press Scan.";
};

// Safe memory helpers (ReadProcessMemory on our own process never crashes).
bool SafeRead(uintptr_t addr, void* out, size_t size);
bool SafeWrite(uintptr_t addr, const void* data, size_t size);

} // namespace scan
