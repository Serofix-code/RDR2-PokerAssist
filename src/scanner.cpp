// scanner.cpp - see scanner.h
#include "scanner.h"
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>

namespace scan {

// ------------------------------------------------------------------ encodings
//
// encoding e in [0,192):  perm = e % 24 (suit order), rest = e / 24
//   bit0 of rest: 0 = rank*4+suit, 1 = suit*13+rank
//   bit1 of rest: 0 = ranks 2..A as 0..12, 1 = ranks A..K as 0..12 (ace low)
//   bit2 of rest: value base 0 or 1

namespace {

int EncodeWith(const int (*perm)[4], int card, int e) {
    int r = card >> 2, s = card & 3;
    int rest = e / 24;
    int r2 = (rest & 2) ? (r == 12 ? 0 : r + 1) : r;
    int s2 = perm[e % 24][s];
    int v = (rest & 1) ? s2 * 13 + r2 : r2 * 4 + s2;
    return v + ((rest & 4) ? 1 : 0);
}

struct Tables {
    int perm[24][4];
    int dec[kNumEncodings][kMaxValue + 1];
    Tables() {
        int p[4] = {0, 1, 2, 3};
        int n = 0;
        do { memcpy(perm[n++], p, sizeof p); } while (std::next_permutation(p, p + 4));
        for (auto& row : dec) for (int& v : row) v = -1;
        for (int e = 0; e < kNumEncodings; ++e)
            for (int c = 0; c < 52; ++c) dec[e][EncodeWith(perm, c, e)] = c;
    }
};

const Tables& T() {
    static Tables t;
    return t;
}

int Idx(int v0, int v1) { return v0 * (kMaxValue + 1) + v1; }
constexpr int kTableSize = (kMaxValue + 1) * (kMaxValue + 1);
constexpr int kLockMax = 16;               // lock once this few candidates are left
constexpr int kSeatRange = 8;              // look this many seats either side of you
constexpr intptr_t kMaxSeatStride = 4096;
constexpr intptr_t kSnapW = kSeatRange * kMaxSeatStride + 0x100;
constexpr uintptr_t kAddrMask = (uintptr_t(1) << 47) - 1;

struct PageReader {
    uintptr_t base = 0;
    size_t len = 0;
    uint8_t data[8192];
    bool Get32(uintptr_t a, int32_t& v) {
        if (!(len && a >= base && a + 4 <= base + len)) {
            base = a & ~uintptr_t(0xFFF);
            if (SafeRead(base, data, 8192)) len = 8192;
            else if (SafeRead(base, data, 4096)) len = 4096;
            else len = 0;
            if (!len || a + 4 > base + len) { len = 0; return false; }
        }
        memcpy(&v, data + (a - base), 4);
        return true;
    }
};

int ReadCard(uintptr_t a, int enc) {
    int32_t v;
    if (!SafeRead(a, &v, 4)) return -1;
    return Decode(v, enc);
}

std::string Commas(uint64_t n) {
    std::string s = std::to_string(n);
    for (int i = int(s.size()) - 3; i > 0; i -= 3) s.insert(size_t(i), ",");
    return s;
}

template <class F>
void ForEachWritableRegion(F f) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    uintptr_t p = uintptr_t(si.lpMinimumApplicationAddress);
    const uintptr_t end = uintptr_t(si.lpMaximumApplicationAddress);
    MEMORY_BASIC_INFORMATION mbi;
    while (p < end && VirtualQuery(reinterpret_cast<void*>(p), &mbi, sizeof mbi)) {
        uintptr_t base = uintptr_t(mbi.BaseAddress);
        size_t size = mbi.RegionSize;
        const DWORD bad = PAGE_GUARD | PAGE_NOCACHE | PAGE_WRITECOMBINE | PAGE_NOACCESS;
        const DWORD good = PAGE_READWRITE | PAGE_EXECUTE_READWRITE;
        if (mbi.State == MEM_COMMIT && mbi.Type == MEM_PRIVATE && !(mbi.Protect & bad) && (mbi.Protect & good))
            if (!f(base, size)) return;
        if (base + size <= p) break;
        p = base + size;
    }
}

int FirstBit(const Mask& m) {
    for (int e = 0; e < kNumEncodings; ++e) if (m[size_t(e)]) return e;
    return -1;
}

} // namespace

int Encode(int card, int e) {
    if (card < 0 || card > 51 || e < 0 || e >= kNumEncodings) return -1;
    return EncodeWith(T().perm, card, e);
}

int Decode(int value, int e) {
    if (value < 0 || value > kMaxValue || e < 0 || e >= kNumEncodings) return -1;
    return T().dec[e][value];
}

std::string EncodingName(int e) {
    if (e < 0 || e >= kNumEncodings) return "unknown";
    int rest = e / 24;
    const char* suits = "cdhs";
    char order[5] = {};
    for (int s = 0; s < 4; ++s) order[T().perm[e % 24][s]] = suits[s];
    char buf[96];
    snprintf(buf, sizeof buf, "#%d %s, %s, base %d, suits %s", e,
             (rest & 1) ? "suit*13+rank" : "rank*4+suit", (rest & 2) ? "A low" : "A high",
             (rest & 4) ? 1 : 0, order);
    return buf;
}

bool SafeRead(uintptr_t addr, void* out, size_t size) {
    SIZE_T n = 0;
    return ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<LPCVOID>(addr), out, size, &n) && n == size;
}

bool SafeWrite(uintptr_t addr, const void* data, size_t size) {
    SIZE_T n = 0;
    return WriteProcessMemory(GetCurrentProcess(), reinterpret_cast<LPVOID>(addr), data, size, &n) && n == size;
}

// ------------------------------------------------------------------ config / accessors

Scanner::Scanner() { (void)T(); }
Scanner::~Scanner() { Cancel(); }

void Scanner::SetStrides(const std::vector<int>& s) {
    std::lock_guard<std::mutex> g(mu_);
    strides_.clear();
    for (int v : s)
        if (v >= 4 && v <= 252 && v % 4 == 0 && strides_.size() < 4) strides_.push_back(v);
    if (strides_.empty()) strides_ = {4, 8};
}
void Scanner::SetMaxRegionBytes(uint64_t b) { std::lock_guard<std::mutex> g(mu_); maxRegion_ = b; }
void Scanner::SetCandidateCap(size_t c) { std::lock_guard<std::mutex> g(mu_); if (c) cap_ = c; }
void Scanner::SetScanRange(uintptr_t lo, uintptr_t hi) { std::lock_guard<std::mutex> g(mu_); rangeLo_ = lo; rangeHi_ = hi; }

void Scanner::AddExcludeRange(uintptr_t lo, uintptr_t hi) {
    std::lock_guard<std::mutex> g(mu_);
    if (hi > lo) excludes_.push_back({lo, hi});
}

void Scanner::SetKnownLayout(const Layout& l) {
    std::lock_guard<std::mutex> g(mu_);
    if (l.encoding >= 0 && l.encoding < kNumEncodings) layout_.encoding = l.encoding;
    if (l.cardStride >= 4 && l.cardStride % 4 == 0) layout_.cardStride = l.cardStride;
    if (l.seatStride > 0 && l.seatStride % 4 == 0) {
        layout_.seatStride = l.seatStride;
        layout_.seatStrideGuessed = l.seatStrideGuessed;
    }
    layoutFromIni_ = layout_.encoding >= 0 && layout_.cardStride > 0;
}

void Scanner::SetStatus(const std::string& s) { std::lock_guard<std::mutex> g(mu_); status_ = s; }
std::string Scanner::Status() const { std::lock_guard<std::mutex> g(mu_); return status_; }
bool Scanner::Locked() const { std::lock_guard<std::mutex> g(mu_); return locked_; }
int Scanner::ScansDone() const { std::lock_guard<std::mutex> g(mu_); return scans_; }
Layout Scanner::GetLayout() const { std::lock_guard<std::mutex> g(mu_); return layout_; }
bool Scanner::EncodingAmbiguous() const { std::lock_guard<std::mutex> g(mu_); return ambiguous_; }
std::vector<LockedEntry> Scanner::Entries() const { std::lock_guard<std::mutex> g(mu_); return entries_; }
int Scanner::PrimaryIndex() const { std::lock_guard<std::mutex> g(mu_); return int(primary_); }
int Scanner::HandsObserved() const { std::lock_guard<std::mutex> g(mu_); return int(snaps_.size()); }

bool Scanner::LayoutConfirmed() const {
    std::lock_guard<std::mutex> g(mu_);
    return layout_.encoding >= 0 && layout_.cardStride > 0 && (layoutFromIni_ || (locked_ && !ambiguous_));
}

std::vector<uintptr_t> Scanner::LockedAddresses() const {
    std::lock_guard<std::mutex> g(mu_);
    std::vector<uintptr_t> v;
    for (auto& e : entries_) v.push_back(e.addr);
    return v;
}

size_t Scanner::CandidateCount() const {
    std::lock_guard<std::mutex> g(mu_);
    return packed_.empty() ? cands_.size() : packed_.size();
}

bool Scanner::Primary(uintptr_t& a, int& enc, int& s) const {
    if (!locked_ || entries_.empty()) return false;
    const LockedEntry& e = entries_[primary_];
    a = e.addr; enc = e.encoding; s = e.stride;
    return true;
}

void Scanner::CyclePrimary() {
    std::lock_guard<std::mutex> g(mu_);
    if (entries_.size() < 2) return;
    primary_ = (primary_ + 1) % entries_.size();
    const LockedEntry& e = entries_[primary_];
    layout_.encoding = e.encoding;
    layout_.cardStride = e.stride;
    ambiguous_ = e.ambiguous;
    taughtOffsets_.clear();
    seatOffsets_.clear();
    snaps_.clear();
    boardLocated_ = false;
    status_ = "Now reading copy " + std::to_string(primary_ + 1) + " of " + std::to_string(entries_.size()) + ".";
}

Mask Scanner::AllowedEncodings() const {
    Mask m;
    if (layout_.encoding >= 0 && (layoutFromIni_ || (locked_ && !ambiguous_))) m.set(size_t(layout_.encoding));
    else m.set();
    return m;
}

std::vector<int> Scanner::ActiveStrides() const {
    if (layout_.cardStride > 0 && layout_.encoding >= 0 && (layoutFromIni_ || (locked_ && !ambiguous_)))
        return {layout_.cardStride};
    return strides_;
}

void Scanner::BuildTable(int c1, int c2, const Mask& allowed, std::vector<Mask>& table) {
    table.assign(kTableSize, Mask());
    for (int e = 0; e < kNumEncodings; ++e) {
        if (!allowed[size_t(e)]) continue;
        int a = Encode(c1, e), b = Encode(c2, e);
        table[size_t(Idx(a, b))].set(size_t(e));
        table[size_t(Idx(b, a))].set(size_t(e));
    }
}

// ------------------------------------------------------------------ calibration

bool Scanner::StartScan(int c1, int c2) {
    if (c1 < 0 || c1 > 51 || c2 < 0 || c2 > 51 || c1 == c2) {
        SetStatus("Pick two different cards first.");
        return false;
    }
    if (busy_.exchange(true)) return false;
    if (worker_.joinable()) worker_.join();
    cancel_ = false;
    worker_ = std::thread(&Scanner::Worker, this, c1, c2);
    return true;
}

void Scanner::Cancel() {
    cancel_ = true;
    if (worker_.joinable()) worker_.join();
    busy_ = false;
}

void Scanner::Reset() {
    Cancel();
    std::lock_guard<std::mutex> g(mu_);
    scans_ = 0;
    packed_.clear(); packed_.shrink_to_fit();
    cands_.clear(); cands_.shrink_to_fit();
    locked_ = false;
    entries_.clear();
    primary_ = 0;
    taughtOffsets_.clear();
    seatOffsets_.clear();
    snaps_.clear();
    boardLocated_ = false;
    if (!ambiguous_ && layout_.encoding >= 0) layoutFromIni_ = true;   // keep what we learned
    status_ = layoutFromIni_ ? "Reset. Card numbering is known, so 2 hands should be enough."
                             : "Reset. Enter your 2 cards and press Scan.";
}

void Scanner::ForgetEverything() {
    Reset();
    std::lock_guard<std::mutex> g(mu_);
    layout_ = Layout();
    layoutFromIni_ = false;
    ambiguous_ = false;
    status_ = "Forgot everything. Enter your 2 cards and press Scan.";
}

void Scanner::Worker(int c1, int c2) {
    int scans;
    { std::lock_guard<std::mutex> g(mu_); scans = scans_; }
    if (scans == 0) FullScan(c1, c2);
    else Narrow(c1, c2);
    busy_ = false;
}

void Scanner::FullScan(int c1, int c2) {
    std::vector<Mask> table;
    std::vector<int> strides;
    Mask allowed;
    uint64_t maxRegion;
    size_t cap;
    uintptr_t lo, hi;
    std::vector<std::pair<uintptr_t, uintptr_t>> excludes;
    {
        std::lock_guard<std::mutex> g(mu_);
        excludes = excludes_;
        allowed = AllowedEncodings();
        BuildTable(c1, c2, allowed, table);
        strides = ActiveStrides();
        maxRegion = maxRegion_;
        cap = cap_;
        lo = rangeLo_; hi = rangeHi_;
        status_ = "Scanning memory...";
    }
    std::vector<uint8_t> pairOk(kTableSize), rowOk(kMaxValue + 1);
    for (int i = 0; i < kTableSize; ++i) pairOk[size_t(i)] = table[size_t(i)].any();
    for (int v = 0; v <= kMaxValue; ++v)
        for (int w = 0; w <= kMaxValue; ++w) if (pairOk[size_t(Idx(v, w))]) rowOk[size_t(v)] = 1;

    const size_t CH = size_t(1) << 20, OVER = 256;
    uint8_t* buf = static_cast<uint8_t*>(VirtualAlloc(nullptr, CH + OVER, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
    if (!buf) { SetStatus("Out of memory."); return; }
    excludes.push_back({uintptr_t(buf), uintptr_t(buf) + CH + OVER});
    {   // this worker thread's own stack holds the cards we are looking for
        MEMORY_BASIC_INFORMATION mbi;
        NT_TIB* tib = reinterpret_cast<NT_TIB*>(NtCurrentTeb());
        if (VirtualQuery(&mbi, &mbi, sizeof mbi))
            excludes.push_back({uintptr_t(mbi.AllocationBase), uintptr_t(tib->StackBase)});
    }

    std::vector<uint64_t> found;
    bool capHit = false;
    uint64_t scanned = 0;
    DWORD lastStatus = GetTickCount();

    auto scanBuf = [&](uintptr_t addr, size_t len, size_t startLimit) {
        for (size_t off = 0; off < startLimit && off + 4 <= len; off += 4) {
            int32_t v0;
            memcpy(&v0, buf + off, 4);
            if (uint32_t(v0) > uint32_t(kMaxValue) || !rowOk[size_t(v0)]) continue;
            for (size_t si = 0; si < strides.size(); ++si) {
                size_t s = size_t(strides[si]);
                if (off + s + 4 > len) continue;
                int32_t v1;
                memcpy(&v1, buf + off + s, 4);
                if (uint32_t(v1) > uint32_t(kMaxValue) || !pairOk[size_t(Idx(v0, v1))]) continue;
                uint64_t a = uint64_t(addr + off);
                if (a > kAddrMask) continue;
                found.push_back(a | (uint64_t(si) << 47) | (uint64_t(v0) << 49) | (uint64_t(v1) << 55));
            }
        }
    };

    ForEachWritableRegion([&](uintptr_t base, size_t size) -> bool {
        if (cancel_) return false;
        uintptr_t end = base + size;
        if (hi) { base = std::max(base, lo); end = std::min(end, hi); if (base >= end) return true; }
        if (maxRegion && size > maxRegion) return true;
        for (auto& ex : excludes)
            if (base < ex.second && end > ex.first) return true;  // our own buffers / stacks
        for (uintptr_t pos = base; pos < end; pos += CH) {
            size_t span = size_t(std::min<uintptr_t>(CH, end - pos));
            size_t len = size_t(std::min<uintptr_t>(CH + OVER, end - pos));
            if (SafeRead(pos, buf, len)) {
                scanBuf(pos, len, span);
            } else {
                for (uintptr_t pg = pos; pg < pos + span; pg += 4096)
                    if (SafeRead(pg, buf, 4096)) scanBuf(pg, 4096, 4096);
            }
            scanned += span;
            if (found.size() >= cap) { capHit = true; return false; }
            if (cancel_) return false;
            if (GetTickCount() - lastStatus > 250) {
                lastStatus = GetTickCount();
                SetStatus("Scanning... " + Commas(scanned >> 20) + " MB, " + Commas(found.size()) + " candidates");
            }
        }
        return true;
    });
    VirtualFree(buf, 0, MEM_RELEASE);

    std::lock_guard<std::mutex> g(mu_);
    if (cancel_) { status_ = "Scan cancelled."; return; }
    if (found.empty()) {
        status_ = "No matches in " + Commas(scanned >> 20) +
                  " MB. Check the cards you entered. If they are right, the game doesn't store cards as small numbers.";
        return;
    }
    packed_.swap(found);
    firstCards_[0] = c1; firstCards_[1] = c2;
    firstStrides_ = strides;
    firstAllowed_ = allowed;
    scans_ = 1;
    status_ = "Scan 1: " + Commas(packed_.size()) + " candidates (" + Commas(scanned >> 20) +
              " MB). Next hand: enter the NEW cards and Scan again.";
    if (capHit) status_ += " Cap hit - result may be incomplete.";
}

void Scanner::Narrow(int c1, int c2) {
    std::vector<Mask> table2, table1;
    std::vector<uint64_t> packed;
    std::vector<Cand> cands;
    std::vector<int> firstStrides;
    {
        std::lock_guard<std::mutex> g(mu_);
        if ((c1 == firstCards_[0] && c2 == firstCards_[1]) || (c1 == firstCards_[1] && c2 == firstCards_[0])) {
            status_ = "Same cards as the last scan - wait for the next hand.";
            return;
        }
        Mask all; all.set();
        if (!packed_.empty()) {
            BuildTable(firstCards_[0], firstCards_[1], firstAllowed_, table1);
            BuildTable(c1, c2, firstAllowed_, table2);
            packed.swap(packed_);
            firstStrides = firstStrides_;
        } else {
            BuildTable(c1, c2, all, table2);       // candidate masks already restrict encodings
            cands = cands_;
        }
        status_ = "Narrowing...";
    }
    std::vector<Cand> out;
    PageReader* rd = new PageReader();
    size_t done = 0;
    if (!packed.empty()) {
        for (uint64_t p : packed) {
            if (cancel_) break;
            if ((++done & 0xFFFFF) == 0)
                SetStatus("Narrowing... " + Commas(done) + " / " + Commas(packed.size()));
            uintptr_t a = uintptr_t(p & kAddrMask);
            int si = int((p >> 47) & 3), v0 = int((p >> 49) & 63), v1 = int((p >> 55) & 63);
            int s = firstStrides[size_t(si)];
            int32_t n0, n1;
            if (!rd->Get32(a, n0) || !rd->Get32(a + uintptr_t(s), n1)) continue;
            if (uint32_t(n0) > uint32_t(kMaxValue) || uint32_t(n1) > uint32_t(kMaxValue)) continue;
            Mask m = table1[size_t(Idx(v0, v1))] & table2[size_t(Idx(n0, n1))];
            if (m.any()) out.push_back({a, uint8_t(s), m});
        }
    } else {
        for (auto& c : cands) {
            if (cancel_) break;
            int32_t n0, n1;
            if (!rd->Get32(c.addr, n0) || !rd->Get32(c.addr + c.stride, n1)) continue;
            if (uint32_t(n0) > uint32_t(kMaxValue) || uint32_t(n1) > uint32_t(kMaxValue)) continue;
            Mask m = c.mask & table2[size_t(Idx(n0, n1))];
            if (m.any()) out.push_back({c.addr, c.stride, m});
        }
    }
    delete rd;

    std::lock_guard<std::mutex> g(mu_);
    if (cancel_ || out.empty()) {
        if (!packed.empty()) packed_.swap(packed);  // keep the first scan
        if (cancel_) status_ = "Narrowing cancelled.";
        else status_ = locked_ ? "No copy matched these cards - kept the old lock. Check the cards you entered."
                               : "Nothing matched these cards. Check them; if they're right, Reset and start over.";
        return;
    }
    cands_.swap(out);
    firstCards_[0] = c1; firstCards_[1] = c2;
    ++scans_;
    UpdateLock();
}

// Caller holds mu_.
void Scanner::UpdateLock() {
    const size_t n = cands_.size();
    if (n > size_t(kLockMax)) {
        status_ = "Scan " + std::to_string(scans_) + ": " + Commas(n) +
                  " candidates left. Next hand: enter the new cards and Scan again.";
        return;
    }
    std::array<int, kNumEncodings> votes{};
    for (auto& c : cands_)
        for (int e = 0; e < kNumEncodings; ++e) if (c.mask[size_t(e)]) ++votes[size_t(e)];
    const int best = int(std::max_element(votes.begin(), votes.end()) - votes.begin());

    uintptr_t oldAddr = (locked_ && !entries_.empty()) ? entries_[primary_].addr : 0;
    entries_.clear();
    for (auto& c : cands_) {
        LockedEntry le;
        le.addr = c.addr;
        le.stride = c.stride;
        le.encoding = c.mask[size_t(best)] ? best : FirstBit(c.mask);
        le.ambiguous = c.mask.count() > 1;
        entries_.push_back(le);
    }
    std::sort(entries_.begin(), entries_.end(),
              [](const LockedEntry& x, const LockedEntry& y) { return x.addr < y.addr; });

    // Prefer 8-byte slots (game script variables), then an identified numbering.
    int bestScore = -1;
    primary_ = 0;
    for (size_t i = 0; i < entries_.size(); ++i) {
        const LockedEntry& e = entries_[i];
        int sc = (e.stride == 8 ? 4 : 0) + (!e.ambiguous ? 2 : 0) + (e.encoding == best ? 1 : 0);
        if (sc > bestScore) { bestScore = sc; primary_ = i; }
    }
    const LockedEntry& P = entries_[primary_];
    if (oldAddr && P.addr != oldAddr) {
        taughtOffsets_.clear(); seatOffsets_.clear(); snaps_.clear(); boardLocated_ = false;
    }
    layout_.encoding = P.encoding;
    layout_.cardStride = P.stride;
    ambiguous_ = P.ambiguous;
    layoutFromIni_ = false;
    locked_ = true;
    char buf[256];
    snprintf(buf, sizeof buf, "LOCKED: %d cop%s of your hand, card stride %d. %s", int(entries_.size()),
             entries_.size() == 1 ? "y" : "ies", P.stride,
             ambiguous_ ? "Card numbering not certain yet - Scan 1-2 more hands." : "Card numbering identified.");
    status_ = buf;
}

// ------------------------------------------------------------------ structure

bool Scanner::Snap::Get(intptr_t off, int32_t& v) const {
    intptr_t idx = off + kSnapW;
    if (idx < 0 || size_t(idx) + 4 > bytes.size()) return false;
    if (!chunkOk[size_t(idx) / 4096] || !chunkOk[(size_t(idx) + 3) / 4096]) return false;
    memcpy(&v, bytes.data() + idx, 4);
    return true;
}

bool Scanner::TakeSnap(uintptr_t a, int enc, int s, Snap& out) {
    const size_t size = size_t(2 * kSnapW);
    out.bytes.assign(size, 0);
    out.chunkOk.assign((size + 4095) / 4096, 0);
    const uintptr_t start = uintptr_t(intptr_t(a) - kSnapW);
    for (size_t c = 0; c < out.chunkOk.size(); ++c) {
        size_t len = std::min<size_t>(4096, size - c * 4096);
        out.chunkOk[c] = SafeRead(start + c * 4096, out.bytes.data() + c * 4096, len) ? 1 : 0;
    }
    int32_t v0, v1;
    out.mine[0] = out.Get(0, v0) ? Decode(v0, enc) : -1;
    out.mine[1] = out.Get(s, v1) ? Decode(v1, enc) : -1;
    return out.mine[0] >= 0 && out.mine[1] >= 0 && out.mine[0] != out.mine[1];
}

// How many seats around you hold plausible hands at spacing S. Seats must be
// adjacent (one empty seat allowed per side) and, with several hands observed,
// must hold valid cards in every hand and change between hands.
std::vector<intptr_t> Scanner::ConfirmedSeats(intptr_t S, const std::vector<Snap>& snaps, int enc, int s) {
    std::vector<intptr_t> found;
    if (snaps.empty() || S <= 0) return found;
    for (int dir = 1; dir >= -1; dir -= 2) {
        bool gap = false;
        for (int k = 1; k <= kSeatRange; ++k) {
            intptr_t off = intptr_t(dir * k) * S;
            bool ok = true;
            int32_t p0 = 0, p1 = 0;
            for (size_t j = 0; j < snaps.size() && ok; ++j) {
                const Snap& sn = snaps[j];
                int32_t v0, v1;
                if (!sn.Get(off, v0) || !sn.Get(off + s, v1)) { ok = false; break; }
                int x = Decode(v0, enc), y = Decode(v1, enc);
                if (x < 0 || y < 0 || x == y || x == sn.mine[0] || x == sn.mine[1] || y == sn.mine[0] ||
                    y == sn.mine[1]) { ok = false; break; }
                if (j > 0 && v0 == p0 && v1 == p1) { ok = false; break; }
                p0 = v0; p1 = v1;
            }
            if (ok) found.push_back(off);
            else if (!gap) gap = true;
            else break;
        }
    }
    std::sort(found.begin(), found.end());
    return found;
}

void Scanner::ObserveHand() {
    uintptr_t a; int enc, s;
    {
        std::lock_guard<std::mutex> g(mu_);
        if (!Primary(a, enc, s)) return;
    }
    Snap sn;
    if (!TakeSnap(a, enc, s, sn)) return;
    std::lock_guard<std::mutex> g(mu_);
    if (!snaps_.empty() && snaps_.back().mine[0] == sn.mine[0] && snaps_.back().mine[1] == sn.mine[1]) return;
    snaps_.push_back(std::move(sn));
    if (snaps_.size() > 4) snaps_.erase(snaps_.begin());
    if (layout_.seatStride > 0) {
        auto seats = ConfirmedSeats(layout_.seatStride, snaps_, enc, s);
        if (!seats.empty() || snaps_.size() < 2) seatOffsets_ = seats;
    }
}

bool Scanner::GuessSeatStride() {
    uintptr_t a; int enc, s;
    std::vector<Snap> snaps;
    {
        std::lock_guard<std::mutex> g(mu_);
        if (!Primary(a, enc, s)) return false;
        snaps = snaps_;
    }
    if (snaps.empty()) {
        Snap sn;
        if (!TakeSnap(a, enc, s, sn)) return false;
        snaps.push_back(std::move(sn));
    }
    int bestScore = 0;
    intptr_t bestS = 0;
    for (intptr_t S = 2 * s; S <= kMaxSeatStride; S += 4) {
        int sc = SeatScore(S, snaps, enc, s);
        if (sc > bestScore) { bestScore = sc; bestS = S; }
    }
    const int need = snaps.size() >= 2 ? 1 : 2;
    std::lock_guard<std::mutex> g(mu_);
    if (bestScore < need) {
        status_ = "Couldn't work out the seats yet (" + std::to_string(snaps.size()) +
                  " hands seen). Play another hand, or teach one at a showdown.";
        return false;
    }
    layout_.seatStride = int(bestS);
    layout_.seatStrideGuessed = true;
    seatOffsets_ = ConfirmedSeats(bestS, snaps, enc, s);
    status_ = "Seat spacing " + std::to_string(bestS) + " bytes: " + std::to_string(bestScore) +
              " other hands found (" + std::to_string(snaps.size()) + " hands seen).";
    return true;
}

int Scanner::LocateOpponent(int c1, int c2) {
    uintptr_t a; int enc, s;
    std::vector<Snap> snaps;
    {
        std::lock_guard<std::mutex> g(mu_);
        if (!Primary(a, enc, s) || c1 < 0 || c2 < 0 || c1 == c2) return 0;
        snaps = snaps_;
    }
    const int e1 = Encode(c1, enc), e2 = Encode(c2, enc);
    std::vector<intptr_t> hits;
    PageReader* rd = new PageReader();
    for (intptr_t off = -kSeatRange * kMaxSeatStride; off <= kSeatRange * kMaxSeatStride; off += 4) {
        if (off == 0) continue;
        uintptr_t p = uintptr_t(intptr_t(a) + off);
        int32_t v0, v1;
        if (!rd->Get32(p, v0) || !rd->Get32(p + uintptr_t(s), v1)) continue;
        if ((v0 == e1 && v1 == e2) || (v0 == e2 && v1 == e1)) hits.push_back(off);
    }
    delete rd;
    if (hits.empty()) {
        SetStatus("Those cards aren't near your hand. Teach them while they're still on the table.");
        return 0;
    }
    if (snaps.empty()) {
        Snap sn;
        if (TakeSnap(a, enc, s, sn)) snaps.push_back(std::move(sn));
    }

    std::lock_guard<std::mutex> g(mu_);
    for (intptr_t h : hits)
        if (std::find(taughtOffsets_.begin(), taughtOffsets_.end(), h) == taughtOffsets_.end())
            taughtOffsets_.push_back(h);

    // Seat spacing = the divisor of the taught offsets that finds the most seats.
    auto pick = [&](const std::vector<intptr_t>& offs) -> intptr_t {
        int bestScore = -1;
        intptr_t bestS = 0;
        intptr_t o = offs[0] < 0 ? -offs[0] : offs[0];
        for (intptr_t k = 1; k <= kSeatRange; ++k) {
            if (o % k) continue;
            intptr_t S = o / k;
            if (S < 2 * s || S % 4 || S > kMaxSeatStride) continue;
            bool ok = true;
            for (intptr_t x : offs) if (x % S) { ok = false; break; }
            if (!ok) continue;
            int sc = snaps.empty() ? 0 : SeatScore(S, snaps, enc, s);
            if (sc > bestScore || (sc == bestScore && S > bestS)) { bestScore = sc; bestS = S; }
        }
        return bestS;
    };
    intptr_t S = pick(taughtOffsets_);
    if (!S) S = pick({hits[0]});
    if (S) {
        layout_.seatStride = int(S);
        layout_.seatStrideGuessed = false;
        seatOffsets_ = ConfirmedSeats(S, snaps, enc, s);
    }
    status_ = "Found their cards at offset " + std::to_string(hits[0]) +
              (S ? ". Seat spacing " + std::to_string(S) + " bytes." : ".");
    return int(hits.size());
}

bool Scanner::LocateBoard(int f1, int f2, int f3) {
    uintptr_t a; int enc, s;
    {
        std::lock_guard<std::mutex> g(mu_);
        if (!Primary(a, enc, s)) return false;
    }
    int want[3] = {f1, f2, f3};
    if (f1 < 0 || f2 < 0 || f3 < 0 || f1 == f2 || f1 == f3 || f2 == f3) return false;
    int sortedWant[3] = {f1, f2, f3};
    std::sort(sortedWant, sortedWant + 3);
    std::vector<int> strides = {s};
    if (s != 4) strides.push_back(4);
    if (s != 8) strides.push_back(8);
    const intptr_t W = 0x10000;
    PageReader* rd = new PageReader();
    bool found = false;
    intptr_t foundOff = 0;
    int foundStride = s;
    for (int bs : strides) {
        bool haveLoose = false;
        intptr_t loose = 0;
        bool exact = false;
        for (intptr_t off = -W; off <= W; off += 4) {
            uintptr_t p = uintptr_t(intptr_t(a) + off);
            int got[3];
            bool ok = true;
            for (int i = 0; i < 3 && ok; ++i) {
                int32_t v;
                if (!rd->Get32(p + uintptr_t(i * bs), v)) { ok = false; break; }
                got[i] = Decode(v, enc);
                if (got[i] < 0) ok = false;
            }
            if (!ok) continue;
            if (got[0] == want[0] && got[1] == want[1] && got[2] == want[2]) {
                foundOff = off; exact = true; break;
            }
            if (!haveLoose) {
                std::sort(got, got + 3);
                if (got[0] == sortedWant[0] && got[1] == sortedWant[1] && got[2] == sortedWant[2]) {
                    loose = off; haveLoose = true;
                }
            }
        }
        if (exact || haveLoose) {
            found = true;
            if (!exact) foundOff = loose;
            foundStride = bs;
            break;
        }
    }
    delete rd;
    std::lock_guard<std::mutex> g(mu_);
    if (!found) {
        status_ = "Board not found near your hand. Enter the flop as dealt, while it's on the table.";
        return false;
    }
    boardOffset_ = foundOff;
    boardStride_ = foundStride;
    boardLocated_ = true;
    status_ = "Board found at offset " + std::to_string(foundOff) + ".";
    return true;
}

// ------------------------------------------------------------------ read / write

State Scanner::Read() const {
    State st;
    uintptr_t a; int enc, s;
    std::vector<intptr_t> taught, seatOffs;
    bool boardOn;
    intptr_t boardOff;
    int boardStride;
    {
        std::lock_guard<std::mutex> g(mu_);
        if (!Primary(a, enc, s)) return st;
        taught = taughtOffsets_; seatOffs = seatOffsets_;
        boardOn = boardLocated_; boardOff = boardOffset_; boardStride = boardStride_;
    }
    st.locked = true;
    st.mine[0] = ReadCard(a, enc);
    st.mine[1] = ReadCard(a + uintptr_t(s), enc);
    if (st.mine[0] == st.mine[1]) st.mine[0] = st.mine[1] = -1;

    bool used[52] = {};
    for (int c : st.mine) if (c >= 0) used[c] = true;

    if (boardOn) {
        st.boardLocated = true;
        for (int i = 0; i < 5; ++i) {
            int c = ReadCard(uintptr_t(intptr_t(a) + boardOff + i * boardStride), enc);
            if (c < 0 || used[c]) break;
            used[c] = true;
            st.board.push_back(c);
        }
        if (st.board.size() < 3) {               // 1-2 cards is not a real board
            for (int c : st.board) used[c] = false;
            st.board.clear();
        }
    }

    std::vector<intptr_t> offs = taught;
    offs.insert(offs.end(), seatOffs.begin(), seatOffs.end());
    std::sort(offs.begin(), offs.end());
    offs.erase(std::unique(offs.begin(), offs.end()), offs.end());
    for (intptr_t o : offs) {
        uintptr_t p = uintptr_t(intptr_t(a) + o);
        int x = ReadCard(p, enc), y = ReadCard(p + uintptr_t(s), enc);
        if (x < 0 || y < 0 || x == y || used[x] || used[y]) continue;
        used[x] = used[y] = true;
        Seat seat;
        seat.offset = o;
        seat.cards[0] = x; seat.cards[1] = y;
        st.seats.push_back(seat);
    }
    return st;
}

int Scanner::WriteMyCards(int c1, int c2) {
    std::vector<LockedEntry> entries;
    {
        std::lock_guard<std::mutex> g(mu_);
        if (!locked_) return 0;
        entries = entries_;
    }
    int n = 0;
    for (auto& e : entries) {
        int32_t v1 = Encode(c1, e.encoding), v2 = Encode(c2, e.encoding);
        if (v1 < 0 || v2 < 0) continue;
        if (SafeWrite(e.addr, &v1, 4) && SafeWrite(e.addr + uintptr_t(e.stride), &v2, 4)) ++n;
    }
    return n;
}

bool Scanner::WriteSeatCards(intptr_t offset, int c1, int c2) {
    uintptr_t a; int enc, s;
    {
        std::lock_guard<std::mutex> g(mu_);
        if (!Primary(a, enc, s)) return false;
    }
    int32_t v1 = Encode(c1, enc), v2 = Encode(c2, enc);
    if (v1 < 0 || v2 < 0) return false;
    uintptr_t p = uintptr_t(intptr_t(a) + offset);
    return SafeWrite(p, &v1, 4) && SafeWrite(p + uintptr_t(s), &v2, 4);
}

} // namespace scan
