// main.cpp - PokerAssist: peek, advisor and auto-win for RDR2 Story Mode poker.
// A ScriptHookRDR2 .asi script. ScriptHookRDR2 only runs in Story Mode.
#include "cards.h"
#include "pokertable.h"
#include "scanner.h"
#include "shv.h"
#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <new>
#include <set>
#include <string>
#include <vector>

using namespace poker;

namespace {

// ------------------------------------------------------------------ files & config

HMODULE g_module = nullptr;
char g_iniPath[MAX_PATH] = {};
char g_logPath[MAX_PATH] = {};
char g_cmdPath[MAX_PATH] = {};     // PokerAssist.cmd: commands written by a helper outside the game
char g_statePath[MAX_PATH] = {};   // PokerAssist.state.txt: what the mod sees, refreshed every second

void Log(const char* fmt, ...) {
    FILE* f = nullptr;
    if (fopen_s(&f, g_logPath, "a") || !f) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(f, "[%02d:%02d:%02d] ", t.wHour, t.wMinute, t.wSecond);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(f, fmt, ap);
    va_end(ap);
    fputc('\n', f);
    fclose(f);
}

struct Config {
    int menuKey = VK_F7, scanKey = VK_F8, rigKey = VK_F9;
    bool peek = true, advisor = true, autoWin = false, nerf = false;
    int extraOpp = 0;
    int iterations = 6000;
    std::vector<int> strides{4, 8};
    int maxRegionMB = 0;
    int candidateCap = 32000000;
} g_cfg;

int IniInt(const char* sec, const char* key, int def) { return int(GetPrivateProfileIntA(sec, key, def, g_iniPath)); }

void IniSet(const char* sec, const char* key, int v) {
    char buf[32];
    snprintf(buf, sizeof buf, "%d", v);
    WritePrivateProfileStringA(sec, key, buf, g_iniPath);
}

int IniKey(const char* key, int def) {   // accepts 118 or 0x76
    char buf[32];
    GetPrivateProfileStringA("Keys", key, "", buf, sizeof buf, g_iniPath);
    if (!buf[0]) return def;
    int v = int(strtol(buf, nullptr, 0));
    return (v > 0 && v < 256) ? v : def;
}

void LoadConfig() {
    g_cfg.menuKey = IniKey("MenuKey", VK_F7);
    g_cfg.scanKey = IniKey("ScanKey", VK_F8);
    g_cfg.rigKey = IniKey("RigKey", VK_F9);
    g_cfg.peek = IniInt("Options", "Peek", 1) != 0;
    g_cfg.advisor = IniInt("Options", "Advisor", 1) != 0;
    g_cfg.autoWin = IniInt("Options", "AutoWin", 0) != 0;
    g_cfg.nerf = IniInt("Options", "GiveOpponentsTrash", 0) != 0;
    g_cfg.extraOpp = std::clamp(IniInt("Options", "UnknownOpponents", 0), 0, 7);
    g_cfg.iterations = std::clamp(IniInt("Options", "AdvisorSamples", 6000), 500, 100000);
    g_cfg.maxRegionMB = std::max(0, IniInt("Scanner", "MaxRegionMB", 0));
    g_cfg.candidateCap = std::max(100000, IniInt("Scanner", "CandidateCap", 32000000));
    char buf[64];
    GetPrivateProfileStringA("Scanner", "CardStrides", "4,8", buf, sizeof buf, g_iniPath);
    g_cfg.strides.clear();
    for (char* p = buf; *p;) {
        int v = int(strtol(p, &p, 10));
        if (v > 0) g_cfg.strides.push_back(v);
        while (*p && (*p < '0' || *p > '9')) ++p;
    }
}

void SaveOptions() {
    IniSet("Options", "Peek", g_cfg.peek);
    IniSet("Options", "Advisor", g_cfg.advisor);
    IniSet("Options", "AutoWin", g_cfg.autoWin);
    IniSet("Options", "GiveOpponentsTrash", g_cfg.nerf);
    IniSet("Options", "UnknownOpponents", g_cfg.extraOpp);
}

scan::Layout LoadLayout() {
    scan::Layout L;
    L.encoding = IniInt("Learned", "Encoding", -1);
    L.cardStride = IniInt("Learned", "CardStride", 0);
    L.seatStride = IniInt("Learned", "SeatStride", 0);
    L.seatStrideGuessed = IniInt("Learned", "SeatStrideGuessed", 0) != 0;
    return L;
}

void SaveLayout(const scan::Layout& L) {
    IniSet("Learned", "Encoding", L.encoding);
    IniSet("Learned", "CardStride", L.cardStride);
    IniSet("Learned", "SeatStride", L.seatStride);
    IniSet("Learned", "SeatStrideGuessed", L.seatStrideGuessed);
}

// The scanner lives in the DLL's own image (not on the heap), so the copy of
// your cards it keeps is never mistaken for the game's.
alignas(scan::Scanner) unsigned char g_scannerStorage[sizeof(scan::Scanner)];
scan::Scanner* g_scan = nullptr;

// ------------------------------------------------------------------ input

bool g_down[256], g_prev[256];
DWORD g_heldSince[256], g_lastRepeat[256];

bool GameFocused() {
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    return pid == GetCurrentProcessId();
}

void PollKeys() {
    const bool focus = GameFocused();
    const DWORD now = GetTickCount();
    for (int vk = 1; vk < 256; ++vk) {
        g_prev[vk] = g_down[vk];
        g_down[vk] = focus && (GetAsyncKeyState(vk) & 0x8000);
        if (g_down[vk] && !g_prev[vk]) g_heldSince[vk] = g_lastRepeat[vk] = now;
    }
}

bool Pressed(int vk, bool repeat = false) {
    if (g_down[vk] && !g_prev[vk]) return true;
    if (repeat && g_down[vk]) {
        DWORD now = GetTickCount();
        if (now - g_heldSince[vk] > 400 && now - g_lastRepeat[vk] > 70) { g_lastRepeat[vk] = now; return true; }
    }
    return false;
}

bool PressedAny(int a, int b, bool repeat = false) { return Pressed(a, repeat) || Pressed(b, repeat); }

// ------------------------------------------------------------------ drawing

struct Col { int r, g, b, a; };
const Col kWhite{235, 235, 235, 255}, kGrey{150, 150, 150, 255}, kGold{230, 190, 90, 255},
    kGreen{120, 220, 120, 255}, kRed{235, 95, 85, 255}, kYellow{240, 220, 110, 255}, kBlue{130, 180, 240, 255};

void Text(const std::string& s, float x, float y, float scale, Col c, bool centre = false) {
    shv::SetTextScale(scale, scale);
    shv::SetTextColor(c.r, c.g, c.b, c.a);
    shv::SetTextCentre(centre);
    shv::DisplayText(shv::VarString(s.c_str()), x, y);
}

void Rect(float x, float y, float w, float h, Col c) { shv::DrawRect(x + w / 2, y + h / 2, w, h, c.r, c.g, c.b, c.a); }

std::vector<std::string> Wrap(const std::string& s, size_t width) {
    std::vector<std::string> out;
    std::string line, word;
    auto flushWord = [&]() {
        if (word.empty()) return;
        if (!line.empty() && line.size() + 1 + word.size() > width) { out.push_back(line); line.clear(); }
        line += (line.empty() ? "" : " ") + word;
        word.clear();
    };
    for (char ch : s) {
        if (ch == ' ') flushWord();
        else word += ch;
    }
    flushWord();
    if (!line.empty()) out.push_back(line);
    return out;
}

std::string g_toast;
DWORD g_toastUntil = 0;
void Toast(const std::string& s) {
    g_toast = s;
    g_toastUntil = GetTickCount() + 4000;
    Log("%s", s.c_str());
}

// ------------------------------------------------------------------ game state

struct Frame {
    bool locked = false;
    int mine[2] = {NO_CARD, NO_CARD};
    std::vector<int> board;
    std::vector<scan::Seat> seats;      // from the poker script: offset = seat number
    bool boardLocated = false;
    bool fromTable = false;             // read straight from the poker script (no calibration)
    std::vector<int> finalBoard;        // predicted full board (poker script only)
    int cursor = -1;
};

std::string g_tableProblem;             // why the poker script couldn't be used, if it's running

// Manual / calibration entries (static: live in the DLL image, never scanned).
int g_cal[2] = {NO_CARD, NO_CARD};
int g_teach[2] = {NO_CARD, NO_CARD};
int g_flop[3] = {NO_CARD, NO_CARD, NO_CARD};
bool g_manual = false;
int g_manualHole[2] = {NO_CARD, NO_CARD};
int g_manualBoard[5] = {NO_CARD, NO_CARD, NO_CARD, NO_CARD, NO_CARD};

std::set<intptr_t> g_folded;
int g_lastMine[2] = {NO_CARD, NO_CARD};
int g_lastRigged[2] = {NO_CARD, NO_CARD};
bool g_riggedThisHand = false;
scan::Layout g_savedLayout;

Advice g_advice;
std::string g_adviceKey;
bool g_adviceFromMemory = false;

bool SameHand(const int a[2], const int b[2]) {
    return (a[0] == b[0] && a[1] == b[1]) || (a[0] == b[1] && a[1] == b[0]);
}

Frame ReadFrame() {
    Frame f;
    uint32_t slots = 0;
    std::string err;
    if (uint64_t* stack = ptable::FindPokerStack(slots, err)) {
        ptable::Snapshot s = ptable::ReadStack(stack, slots);
        g_tableProblem = s.problem;
        if (s.layoutOk) {
            f.fromTable = f.locked = f.boardLocated = true;
            f.mine[0] = s.mine[0];
            f.mine[1] = s.mine[1];
            f.board = s.board;
            f.finalBoard = s.finalBoard;
            f.cursor = s.cursor;
            for (auto& o : s.opponents) {
                if (!IsCard(o.cards[0]) || !IsCard(o.cards[1])) continue;
                scan::Seat x;
                x.offset = o.seat;
                x.cards[0] = o.cards[0];
                x.cards[1] = o.cards[1];
                f.seats.push_back(x);
                if (o.state == 1) g_folded.insert(o.seat);
                else g_folded.erase(o.seat);
            }
            return f;
        }
    } else {
        g_tableProblem = err;
    }
    scan::State st = g_scan->Read();
    f.locked = st.locked;
    f.mine[0] = st.mine[0];
    f.mine[1] = st.mine[1];
    f.board = st.board;
    f.seats = st.seats;
    f.boardLocated = st.boardLocated;
    return f;
}

void OnNewHand(const Frame& f) {
    g_lastMine[0] = f.mine[0];
    g_lastMine[1] = f.mine[1];
    g_folded.clear();
    g_riggedThisHand = false;
    if (!f.fromTable) {
        g_scan->ObserveHand();
        scan::Layout L = g_scan->GetLayout();
        if ((L.seatStride == 0 || L.seatStrideGuessed) && g_scan->HandsObserved() >= 2) g_scan->GuessSeatStride();
    }
    Log("New hand: %s %s", CardStr(f.mine[0]).c_str(), CardStr(f.mine[1]).c_str());
}

bool RigNow(const Frame& f) {
    if (f.fromTable) {   // stack the deck so the rest of the board wins it for you
        uint32_t slots = 0;
        std::string err, note;
        uint64_t* stack = ptable::FindPokerStack(slots, err);
        bool ok = stack && ptable::RigStack(stack, slots, GetTickCount64(), 4000, note);
        if (!stack) note = err.empty() ? "not at a poker table" : err;
        if (ok) g_riggedThisHand = true;
        Toast(ok ? "Auto-win: " + note : "Can't rig: " + note);
        return ok;
    }
    if (!f.locked) { Toast("Calibrate first (F7 > Calibrate)."); return false; }
    std::vector<int> blocked;
    for (auto& s : f.seats) { blocked.push_back(s.cards[0]); blocked.push_back(s.cards[1]); }
    int best[2];
    if (!BestRiggedHole(f.board, blocked, best)) { Toast("Couldn't pick cards to rig."); return false; }
    int n = g_scan->WriteMyCards(best[0], best[1]);
    if (!n) { Toast("Rig failed: couldn't write your cards."); return false; }
    g_lastRigged[0] = g_lastMine[0] = best[0];
    g_lastRigged[1] = g_lastMine[1] = best[1];
    g_riggedThisHand = true;

    int trashed = 0;
    if (g_cfg.nerf) {
        std::vector<int> used = blocked;
        used.push_back(best[0]);
        used.push_back(best[1]);
        for (auto& s : f.seats) {
            if (g_folded.count(s.offset)) continue;
            int w[2];
            if (!WorstHole(f.board, used, w)) break;
            if (g_scan->WriteSeatCards(s.offset, w[0], w[1])) {
                used.push_back(w[0]);
                used.push_back(w[1]);
                ++trashed;
            }
        }
    }
    std::string msg = "Rigged: you hold " + CardStr(best[0]) + " " + CardStr(best[1]) + " (" +
                      DescribeHand(best, f.board) + ")";
    if (f.board.size() < 5) msg += " - board isn't complete, so this isn't a guaranteed win";
    if (trashed) msg += ", " + std::to_string(trashed) + " opponent(s) given trash";
    Toast(msg);
    return true;
}

void UpdateAdvice(const Frame& f) {
    int hole[2];
    std::vector<int> board;
    std::vector<Opponent> opps;
    bool fromMemory = !g_manual && f.locked && IsCard(f.mine[0]) && IsCard(f.mine[1]);
    if (fromMemory) {
        hole[0] = f.mine[0]; hole[1] = f.mine[1];
        board = f.board;
        for (auto& s : f.seats) {
            if (g_folded.count(s.offset)) continue;
            Opponent o;
            o.cards[0] = s.cards[0]; o.cards[1] = s.cards[1];
            opps.push_back(o);
        }
    } else {
        hole[0] = g_manualHole[0]; hole[1] = g_manualHole[1];
        for (int c : g_manualBoard) if (IsCard(c)) board.push_back(c);
    }
    for (int i = 0; i < g_cfg.extraOpp; ++i) opps.push_back(Opponent());

    std::string key = std::to_string(fromMemory) + ":" + CardStr(hole[0]) + CardStr(hole[1]) + "|" + CardsStr(board) + "|";
    for (auto& o : opps) key += CardStr(o.cards[0]) + CardStr(o.cards[1]) + ",";
    if (key == g_adviceKey) return;
    g_adviceKey = key;
    g_adviceFromMemory = fromMemory;
    g_advice = Advise(hole, board, opps, g_cfg.iterations, GetTickCount64());
}

// ------------------------------------------------------------------ menu

struct Item {
    std::string label, value;
    bool selectable = true;
    Col color = kWhite;
    std::function<void(int)> lr;
    std::function<void()> enter, del;
};

enum Page { kMain, kCalibrate, kTeach, kSeats, kManual, kPages };
const char* kPageNames[] = {"Main", "Calibrate", "Teach (showdown / flop)", "Seats", "Manual cards"};
bool g_menuOpen = false;
Page g_page = kMain;
int g_sel[kPages] = {};

Item Info(const std::string& s, Col c = kGrey) {
    Item it;
    it.label = s;
    it.selectable = false;
    it.color = c;
    return it;
}

Item Action(const std::string& label, std::function<void()> fn, const std::string& value = "") {
    Item it;
    it.label = label;
    it.value = value;
    it.enter = std::move(fn);
    return it;
}

Item Toggle(const std::string& label, bool* v) {
    Item it;
    it.label = label;
    it.value = *v ? "ON" : "OFF";
    it.enter = [v] { *v = !*v; SaveOptions(); };
    it.lr = [v](int) { *v = !*v; SaveOptions(); };
    return it;
}

Item CardItem(const std::string& label, int* card) {
    Item it;
    it.label = label;
    it.value = IsCard(*card) ? CardName(*card) : "--  (press Right)";
    it.lr = [card](int d) {
        if (!IsCard(*card)) *card = d > 0 ? MakeCard(0, 3) : MakeCard(12, 3);
        else *card = MakeCard((Rank(*card) + d + 13) % 13, Suit(*card));
    };
    it.enter = [card] {
        if (!IsCard(*card)) *card = MakeCard(12, 3);
        else *card = MakeCard(Rank(*card), (Suit(*card) + 1) % 4);
    };
    it.del = [card] { *card = NO_CARD; };
    return it;
}

Item PageLink(const std::string& label, Page p) {
    return Action(label + "  >", [p] { g_page = p; });
}

void AddWrapped(std::vector<Item>& items, const std::string& s, Col c = kGrey) {
    for (auto& line : Wrap(s, 58)) items.push_back(Info(line, c));
}

void StartScanFromMenu() {
    if (g_scan->Busy()) { Toast("A scan is already running."); return; }
    if (!IsCard(g_cal[0]) || !IsCard(g_cal[1]) || g_cal[0] == g_cal[1]) {
        Toast("Enter your two cards first (F7 > Calibrate).");
        return;
    }
    if (g_scan->StartScan(g_cal[0], g_cal[1]))
        Toast("Scanning with " + CardName(g_cal[0]) + " + " + CardName(g_cal[1]) + " ...");
}

std::vector<Item> BuildPage(const Frame& f) {
    std::vector<Item> items;
    switch (g_page) {
    case kMain: {
        items.push_back(Toggle("Peek overlay", &g_cfg.peek));
        items.push_back(Toggle("Advisor overlay", &g_cfg.advisor));
        items.push_back(Toggle("Auto-win (stack the deck)", &g_cfg.autoWin));
        items.push_back(Toggle("Also give opponents trash", &g_cfg.nerf));
        items.push_back(Action("Rig my hand NOW", [] { RigNow(ReadFrame()); }, "F9"));
        Item opp;
        opp.label = "Unknown opponents (advisor)";
        opp.value = "< " + std::to_string(g_cfg.extraOpp) + " >";
        opp.lr = [](int d) { g_cfg.extraOpp = std::clamp(g_cfg.extraOpp + d, 0, 7); SaveOptions(); };
        items.push_back(opp);
        items.push_back(PageLink("Calibrate", kCalibrate));
        items.push_back(PageLink("Teach (showdown / flop)", kTeach));
        items.push_back(PageLink("Seats", kSeats));
        items.push_back(PageLink("Manual cards", kManual));
        items.push_back(Action("Close menu", [] { g_menuOpen = false; }));
        items.push_back(Info(""));
        items.push_back(Info(f.locked ? "Calibrated - reading the table." : "Not calibrated yet.",
                             f.locked ? kGreen : kYellow));
        break;
    }
    case kCalibrate: {
        AddWrapped(items, "1) Sit at a poker table. 2) Enter your two hole cards. 3) Scan. "
                          "Repeat on the next 1-3 hands until it says LOCKED and 'identified'.");
        items.push_back(CardItem("Your card 1", &g_cal[0]));
        items.push_back(CardItem("Your card 2", &g_cal[1]));
        items.push_back(Action(g_scan->ScansDone() == 0 ? "Scan" : "Scan (narrow down)", StartScanFromMenu, "F8"));
        auto entries = g_scan->Entries();
        if (entries.size() > 1) {
            Item cyc;
            cyc.label = "Copy used for reading";
            cyc.value = "< " + std::to_string(g_scan->PrimaryIndex() + 1) + "/" + std::to_string(entries.size()) + " >";
            cyc.lr = [](int) { g_scan->CyclePrimary(); };
            cyc.enter = [] { g_scan->CyclePrimary(); };
            items.push_back(cyc);
        }
        items.push_back(Action("Find seats now", [] { g_scan->GuessSeatStride(); }));
        items.push_back(Action("Reset calibration", [] { g_scan->Reset(); g_lastMine[0] = g_lastMine[1] = NO_CARD; }));
        items.push_back(Action("Forget learned layout", [] {
            g_scan->ForgetEverything();
            g_savedLayout = scan::Layout();
            SaveLayout(g_savedLayout);
            g_lastMine[0] = g_lastMine[1] = NO_CARD;
        }));
        items.push_back(Info(""));
        AddWrapped(items, g_scan->Busy() ? "Working: " + g_scan->Status() : g_scan->Status(),
                   g_scan->Locked() ? kGreen : kYellow);
        scan::Layout L = g_scan->GetLayout();
        char buf[160];
        snprintf(buf, sizeof buf, "Candidates %zu | scans %d | hands seen %d | seat spacing %s",
                 g_scan->CandidateCount(), g_scan->ScansDone(), g_scan->HandsObserved(),
                 L.seatStride ? (std::to_string(L.seatStride) + (L.seatStrideGuessed ? " (guess)" : "")).c_str()
                              : "?");
        items.push_back(Info(buf));
        if (L.encoding >= 0) items.push_back(Info("Numbering " + scan::EncodingName(L.encoding)));
        break;
    }
    case kTeach: {
        AddWrapped(items, "Optional. At a showdown, enter one opponent's revealed cards to pin down where seats are. "
                          "On the flop, enter the 3 flop cards (left to right) so the board can be read.");
        items.push_back(CardItem("Opponent card 1", &g_teach[0]));
        items.push_back(CardItem("Opponent card 2", &g_teach[1]));
        items.push_back(Action("Locate this opponent", [] {
            int n = g_scan->LocateOpponent(g_teach[0], g_teach[1]);
            Toast(n ? "Opponent located." : g_scan->Status());
        }));
        items.push_back(CardItem("Flop card 1", &g_flop[0]));
        items.push_back(CardItem("Flop card 2", &g_flop[1]));
        items.push_back(CardItem("Flop card 3", &g_flop[2]));
        items.push_back(Action("Locate the board", [] {
            bool ok = g_scan->LocateBoard(g_flop[0], g_flop[1], g_flop[2]);
            Toast(ok ? "Board located." : g_scan->Status());
        }));
        items.push_back(Info(""));
        if (!f.locked) items.push_back(Info("Calibrate first.", kYellow));
        else AddWrapped(items, g_scan->Status());
        break;
    }
    case kSeats: {
        AddWrapped(items, "Enter on a seat marks it folded / in hand (the advisor ignores folded seats).");
        if (f.seats.empty()) items.push_back(Info(f.locked ? "No seats found yet." : "Calibrate first.", kYellow));
        for (auto& s : f.seats) {
            Item it;
            bool folded = g_folded.count(s.offset) > 0;
            char lbl[64];
            snprintf(lbl, sizeof lbl, "Seat @%+lld  %s %s", (long long)s.offset, CardStr(s.cards[0]).c_str(),
                     CardStr(s.cards[1]).c_str());
            it.label = lbl;
            it.value = folded ? "folded" : "in hand";
            it.color = folded ? kGrey : kWhite;
            intptr_t off = s.offset;
            it.enter = [off] { if (!g_folded.erase(off)) g_folded.insert(off); };
            it.lr = [off](int) { if (!g_folded.erase(off)) g_folded.insert(off); };
            items.push_back(it);
        }
        break;
    }
    case kManual: {
        AddWrapped(items, "The advisor works without calibration too: enter your cards and the board here.");
        items.push_back(Toggle("Use manual cards", &g_manual));
        items.push_back(CardItem("Your card 1", &g_manualHole[0]));
        items.push_back(CardItem("Your card 2", &g_manualHole[1]));
        for (int i = 0; i < 5; ++i) items.push_back(CardItem("Board " + std::to_string(i + 1), &g_manualBoard[i]));
        items.push_back(Action("Clear board", [] { for (int& c : g_manualBoard) c = NO_CARD; }));
        break;
    }
    default: break;
    }
    return items;
}

void MenuInput(std::vector<Item>& items) {
    int& sel = g_sel[g_page];
    std::vector<int> selectable;
    for (int i = 0; i < int(items.size()); ++i) if (items[size_t(i)].selectable) selectable.push_back(i);
    if (selectable.empty()) {
        if (PressedAny(VK_BACK, VK_NUMPAD0)) g_page = kMain;
        return;
    }
    int pos = 0;
    for (int i = 0; i < int(selectable.size()); ++i) if (selectable[size_t(i)] == sel) pos = i;
    if (PressedAny(VK_UP, VK_NUMPAD8, true)) pos = (pos + int(selectable.size()) - 1) % int(selectable.size());
    if (PressedAny(VK_DOWN, VK_NUMPAD2, true)) pos = (pos + 1) % int(selectable.size());
    sel = selectable[size_t(pos)];
    Item& it = items[size_t(sel)];
    if (PressedAny(VK_LEFT, VK_NUMPAD4, true) && it.lr) it.lr(-1);
    if (PressedAny(VK_RIGHT, VK_NUMPAD6, true) && it.lr) it.lr(+1);
    if (PressedAny(VK_RETURN, VK_NUMPAD5) && it.enter) it.enter();
    if (PressedAny(VK_DELETE, VK_DECIMAL) && it.del) it.del();
    if (PressedAny(VK_BACK, VK_NUMPAD0)) {
        if (g_page == kMain) g_menuOpen = false;
        else g_page = kMain;
    }
}

void DrawMenu(const std::vector<Item>& items) {
    const float x = 0.02f, y = 0.08f, w = 0.40f, lh = 0.026f;
    const int maxRows = 26;
    int sel = g_sel[g_page];
    int first = 0;
    if (int(items.size()) > maxRows) first = std::clamp(sel - maxRows / 2, 0, int(items.size()) - maxRows);
    int rows = std::min(int(items.size()), maxRows);
    Rect(x, y, w, 0.075f + rows * lh + 0.05f, {10, 10, 10, 200});
    Rect(x, y, w, 0.045f, {120, 30, 25, 230});
    Text("POKER ASSIST", x + 0.01f, y + 0.006f, 0.42f, kGold);
    Text(kPageNames[g_page], x + w - 0.01f - 0.0062f * float(strlen(kPageNames[g_page])), y + 0.012f, 0.28f, kWhite);
    float yy = y + 0.055f;
    for (int i = first; i < first + rows; ++i) {
        const Item& it = items[size_t(i)];
        if (i == sel && it.selectable) Rect(x + 0.004f, yy - 0.002f, w - 0.008f, lh, {200, 200, 200, 60});
        Text(it.label, x + 0.012f, yy, 0.30f, it.color);
        if (!it.value.empty()) Text(it.value, x + 0.215f, yy, 0.30f, i == sel ? kGold : kBlue);
        yy += lh;
    }
    yy += 0.006f;
    Text("Up/Down move   Left/Right change   Enter select/suit", x + 0.012f, yy, 0.24f, kGrey);
    Text("Del clear card   Backspace back   (numpad works too)", x + 0.012f, yy + 0.02f, 0.24f, kGrey);
}

// ------------------------------------------------------------------ overlays

struct Panel {
    float x, y, w;
    std::vector<std::pair<std::string, Col>> lines;
    std::vector<float> scales;
    void Add(const std::string& s, Col c = kWhite, float scale = 0.30f) { lines.push_back({s, c}); scales.push_back(scale); }
    float Draw(const char* title) {
        float h = 0.04f;
        for (float s : scales) h += 0.085f * s;
        Rect(x, y, w, h + 0.01f, {10, 10, 10, 175});
        Text(title, x + 0.008f, y + 0.005f, 0.34f, kGold);
        float yy = y + 0.035f;
        for (size_t i = 0; i < lines.size(); ++i) {
            Text(lines[i].first, x + 0.008f, yy, scales[i], lines[i].second);
            yy += 0.085f * scales[i];
        }
        return y + h + 0.02f;
    }
};

float DrawPeek(const Frame& f, float y) {
    Panel p{0.70f, y, 0.28f, {}, {}};
    if (!f.locked) {
        if (!g_tableProblem.empty()) p.Add("Poker table: " + g_tableProblem, kRed, 0.26f);
        else p.Add("Not at a poker table", kGrey);
        return p.Draw("PEEK");
    }
    if (!IsCard(f.mine[0])) {
        p.Add("Waiting for a deal...", kGrey);
        return p.Draw("PEEK");
    }
    p.Add("You:  " + CardStr(f.mine[0]) + " " + CardStr(f.mine[1]) + "   " + DescribeHand(f.mine, f.board), kGreen);
    if (f.boardLocated) p.Add("Board: " + (f.board.empty() ? std::string("(none yet)") : CardsStr(f.board)));
    else p.Add("Board: not located (Teach > flop)", kGrey, 0.26f);
    if (f.finalBoard.size() == 5 && f.board.size() < 5) {
        std::vector<int> next(f.finalBoard.begin() + std::ptrdiff_t(f.board.size()), f.finalBoard.end());
        p.Add("Coming next: " + CardsStr(next), kBlue, 0.26f);
    }
    if (f.seats.empty() && !f.fromTable) {
        p.Add("Opponents: not found yet", kYellow);
        p.Add("Play 1-2 more hands, or teach one at a showdown", kGrey, 0.24f);
    }
    for (auto& s : f.seats) {
        bool folded = g_folded.count(s.offset) > 0;
        char lbl[32];
        if (f.fromTable) snprintf(lbl, sizeof lbl, "Seat %lld", (long long)s.offset + 1);
        else snprintf(lbl, sizeof lbl, "@%+lld", (long long)s.offset);
        std::string line = std::string(lbl) + ":  " + CardStr(s.cards[0]) + " " + CardStr(s.cards[1]) + "   " +
                           DescribeHand(s.cards, f.board);
        if (folded) line += "  (folded)";
        p.Add(line, folded ? kGrey : kWhite);
    }
    return p.Draw("PEEK");
}

float DrawAdvisor(const Frame& f, float y) {
    Panel p{0.70f, y, 0.28f, {}, {}};
    const Advice& a = g_advice;
    if (!a.valid) {
        p.Add(g_manual || !f.locked ? "Enter your cards in Manual cards" : "Waiting for your cards...", kGrey);
        return p.Draw("ADVISOR");
    }
    p.Add("Hand: " + a.handName);
    // Poker script: the rest of the board is already decided, so say how the hand ends.
    if (f.fromTable && !g_manual && f.finalBoard.size() == 5 && IsCard(f.mine[0]) && IsCard(f.mine[1])) {
        auto score = [&](const int h[2]) {
            int c[7] = {h[0], h[1]};
            for (int i = 0; i < 5; ++i) c[2 + i] = f.finalBoard[size_t(i)];
            return Evaluate(c, 7);
        };
        uint32_t me = score(f.mine);
        std::string beatenBy;
        bool tie = false;
        for (auto& s : f.seats) {
            if (g_folded.count(s.offset)) continue;
            uint32_t o = score(s.cards);
            if (o > me && beatenBy.empty()) beatenBy = "Seat " + std::to_string(s.offset + 1) + " (" + DescribeScore(o) + ")";
            if (o == me) tie = true;
        }
        if (!beatenBy.empty()) {
            p.Add("FOLD - you lose at showdown", kRed, 0.40f);
            p.Add("You'd lose to " + beatenBy, kGrey, 0.26f);
            p.Add(g_cfg.autoWin ? "(auto-win will try to fix this)" : "Or press F9 to rig the board", kGrey, 0.24f);
        } else if (tie) {
            p.Add("CALL - you split the pot", kYellow, 0.40f);
        } else {
            p.Add("RAISE - you WIN at showdown", kGreen, 0.40f);
            p.Add("Final hand: " + DescribeScore(me) + ". Bet big, don't fold.", kGrey, 0.26f);
        }
        if (g_cfg.autoWin) p.Add(g_riggedThisHand ? "Auto-win: done this hand" : "Auto-win: on", kGreen, 0.26f);
        return p.Draw("ADVISOR");
    }
    char buf[160];
    snprintf(buf, sizeof buf, "Win chance %.0f%%%s  vs %d known + %d unknown", a.equity * 100.0,
             a.exact ? " (exact)" : "", a.knownOpponents, a.unknownOpponents);
    p.Add(buf);
    Col c = kYellow;
    if (a.action.rfind("FOLD", 0) == 0) c = kRed;
    else if (a.action.rfind("RAISE", 0) == 0 || a.action.rfind("ALL IN", 0) == 0) c = kGreen;
    p.Add(a.action, c, 0.40f);
    if (!a.detail.empty()) p.Add(a.detail, kGrey, 0.24f);
    if (!a.outsLabel.empty()) {
        std::string outs;
        for (size_t i = 0; i < a.outs.size() && i < 14; ++i) outs += CardStr(a.outs[i]) + " ";
        if (a.outs.size() > 14) outs += "...";
        p.Add(a.outsLabel + " (" + std::to_string(a.outs.size()) + "):", kBlue, 0.26f);
        if (!outs.empty()) p.Add(outs, kWhite, 0.26f);
    }
    if (a.knownOpponents == 0 && a.unknownOpponents <= 1 && g_cfg.extraOpp == 0)
        p.Add("Tip: set 'Unknown opponents' in the menu", kGrey, 0.24f);
    if (g_cfg.autoWin) {
        if (!f.locked) p.Add("Auto-win: needs calibration", kYellow, 0.26f);
        else if (!f.boardLocated) p.Add("Auto-win: needs the board (Teach > flop)", kYellow, 0.26f);
        else p.Add(g_riggedThisHand ? "Auto-win: rigged this hand" : "Auto-win: armed for the river", kGreen, 0.26f);
    }
    return p.Draw("ADVISOR");
}

// ------------------------------------------------------------------ remote control
//
// A helper outside the game can drive calibration by writing PokerAssist.cmd,
// one command per line:  scan 5d 5h | board Qc Ks Jc | opp Ah Kd | rig | reset | forget
// The mod deletes the file after running it. PokerAssist.state.txt reports back.

int ParseAnyCard(std::string s) {
    if (s.size() == 3 && s[0] == '1' && s[1] == '0') s = std::string("T") + s[2];
    return ParseCard(s);
}

void RunCommand(const std::string& line) {
    std::vector<std::string> w;
    for (size_t i = 0; i < line.size();) {
        while (i < line.size() && isspace((unsigned char)line[i])) ++i;
        size_t j = i;
        while (j < line.size() && !isspace((unsigned char)line[j])) ++j;
        if (j > i) w.push_back(line.substr(i, j - i));
        i = j;
    }
    if (w.empty()) return;
    std::string cmd = w[0];
    for (char& ch : cmd) ch = char(tolower((unsigned char)ch));
    std::vector<int> cards;
    for (size_t i = 1; i < w.size(); ++i) cards.push_back(ParseAnyCard(w[i]));
    auto okCards = [&](size_t n) {
        if (cards.size() != n) return false;
        for (int c : cards) if (!IsCard(c)) return false;
        return true;
    };
    Log("Command: %s", line.c_str());
    if (cmd == "scan" && okCards(2)) {
        g_cal[0] = cards[0]; g_cal[1] = cards[1];
        StartScanFromMenu();
    } else if (cmd == "board" && okCards(3)) {
        for (int i = 0; i < 3; ++i) g_flop[i] = cards[size_t(i)];
        Toast(g_scan->LocateBoard(cards[0], cards[1], cards[2]) ? "Board located." : g_scan->Status());
    } else if (cmd == "opp" && okCards(2)) {
        g_teach[0] = cards[0]; g_teach[1] = cards[1];
        Toast(g_scan->LocateOpponent(cards[0], cards[1]) ? "Opponent located." : g_scan->Status());
    } else if (cmd == "rig") {
        RigNow(ReadFrame());
    } else if (cmd == "reset") {
        g_scan->Reset();
        g_lastMine[0] = g_lastMine[1] = NO_CARD;
        Toast("Calibration reset.");
    } else if (cmd == "forget") {
        g_scan->ForgetEverything();
        g_savedLayout = scan::Layout();
        SaveLayout(g_savedLayout);
        g_lastMine[0] = g_lastMine[1] = NO_CARD;
        Toast("Forgot the learned layout.");
    } else if (cmd == "seats") {
        g_scan->GuessSeatStride();
        Toast(g_scan->Status());
    } else {
        Log("Unknown or malformed command: %s", line.c_str());
    }
}

void PollCommands() {
    static DWORD last = 0;
    if (GetTickCount() - last < 300) return;
    last = GetTickCount();
    if (GetFileAttributesA(g_cmdPath) == INVALID_FILE_ATTRIBUTES) return;
    FILE* f = nullptr;
    if (fopen_s(&f, g_cmdPath, "r") || !f) return;
    std::vector<std::string> lines;
    char buf[256];
    while (fgets(buf, sizeof buf, f)) lines.push_back(buf);
    fclose(f);
    DeleteFileA(g_cmdPath);
    for (auto& l : lines) RunCommand(l);
}

void WriteState(const Frame& f) {
    static DWORD last = 0;
    if (GetTickCount() - last < 1000) return;
    last = GetTickCount();
    std::string tmp = std::string(g_statePath) + ".tmp";
    FILE* o = nullptr;
    if (fopen_s(&o, tmp.c_str(), "w") || !o) return;
    SYSTEMTIME t;
    GetLocalTime(&t);
    scan::Layout L = g_scan->GetLayout();
    fprintf(o, "time %02d:%02d:%02d\n", t.wHour, t.wMinute, t.wSecond);
    fprintf(o, "table %d\ntable_problem %s\nfinal %s\ncursor %d\nrigged %d\n", (int)f.fromTable,
            g_tableProblem.c_str(), CardsStr(f.finalBoard).c_str(), f.cursor, (int)g_riggedThisHand);
    fprintf(o, "busy %d\nlocked %d\nconfirmed %d\nscans %d\ncandidates %zu\nhands_seen %d\n", (int)g_scan->Busy(),
            (int)f.locked, (int)g_scan->LayoutConfirmed(), g_scan->ScansDone(), g_scan->CandidateCount(),
            g_scan->HandsObserved());
    fprintf(o, "status %s\n", g_scan->Status().c_str());
    fprintf(o, "encoding %d\ncard_stride %d\nseat_stride %d%s\n", L.encoding, L.cardStride, L.seatStride,
            L.seatStrideGuessed ? " (guess)" : "");
    fprintf(o, "copies %zu\n", g_scan->Entries().size());
    fprintf(o, "mine %s %s\n", CardStr(f.mine[0]).c_str(), CardStr(f.mine[1]).c_str());
    fprintf(o, "board %s\nboard_located %d\n", CardsStr(f.board).c_str(), (int)f.boardLocated);
    for (auto& s : f.seats)
        fprintf(o, "seat %+lld %s %s%s\n", (long long)s.offset, CardStr(s.cards[0]).c_str(), CardStr(s.cards[1]).c_str(),
                g_folded.count(s.offset) ? " folded" : "");
    if (g_advice.valid)
        fprintf(o, "advice %s | win %.0f%% | %s\n", g_advice.action.c_str(), g_advice.equity * 100.0,
                g_advice.handName.c_str());
    fclose(o);
    MoveFileExA(tmp.c_str(), g_statePath, MOVEFILE_REPLACE_EXISTING);
}

// ------------------------------------------------------------------ main loop

void Tick() {
    PollKeys();
    static bool wasBusy = false;
    const bool busy = g_scan->Busy();
    if (wasBusy && !busy) Toast("Scan finished: " + g_scan->Status());   // also goes to the log
    wasBusy = busy;
    Frame f = ReadFrame();

    if (f.locked && IsCard(f.mine[0]) && IsCard(f.mine[1]) && !SameHand(f.mine, g_lastMine) &&
        !SameHand(f.mine, g_lastRigged))
        OnNewHand(f);

    if (g_scan->LayoutConfirmed()) {
        scan::Layout L = g_scan->GetLayout();
        if (L.encoding != g_savedLayout.encoding || L.cardStride != g_savedLayout.cardStride ||
            L.seatStride != g_savedLayout.seatStride || L.seatStrideGuessed != g_savedLayout.seatStrideGuessed) {
            SaveLayout(L);
            g_savedLayout = L;
            Log("Saved layout: %s, card stride %d, seat stride %d", scan::EncodingName(L.encoding).c_str(),
                L.cardStride, L.seatStride);
        }
    }

    // Poker script: once the deal has settled (deck cursor still for ~1 s), stack the deck once per hand.
    static int lastCursor = -2;
    static DWORD cursorSince = 0;
    if (f.cursor != lastCursor) { lastCursor = f.cursor; cursorSince = GetTickCount(); }
    if (g_cfg.autoWin && f.fromTable && !g_riggedThisHand && IsCard(f.mine[0]) && IsCard(f.mine[1]) &&
        f.board.size() < 5 && GetTickCount() - cursorSince > 1000) {
        RigNow(f);
        g_riggedThisHand = true;   // one try per hand, even if no winning board exists
        f = ReadFrame();
    }
    if (g_cfg.autoWin && !f.fromTable && f.locked && f.board.size() == 5 && !g_riggedThisHand && IsCard(f.mine[0])) {
        RigNow(f);
        f = ReadFrame();
    }

    if (Pressed(g_cfg.menuKey)) g_menuOpen = !g_menuOpen;
    if (Pressed(g_cfg.scanKey)) StartScanFromMenu();
    if (Pressed(g_cfg.rigKey)) { RigNow(f); f = ReadFrame(); }

    PollCommands();
    f = ReadFrame();
    UpdateAdvice(f);
    WriteState(f);

    float y = 0.05f;
    if (g_cfg.peek) y = DrawPeek(f, y);
    if (g_cfg.advisor) DrawAdvisor(f, y);

    if (g_menuOpen) {
        std::vector<Item> items = BuildPage(f);
        MenuInput(items);
        if (g_menuOpen) DrawMenu(BuildPage(f));
    }
    if (GetTickCount() < g_toastUntil) {
        auto lines = Wrap(g_toast, 80);
        Rect(0.25f, 0.015f, 0.5f, 0.012f + 0.026f * float(lines.size()), {10, 10, 10, 210});
        for (size_t i = 0; i < lines.size(); ++i) Text(lines[i], 0.5f, 0.018f + 0.026f * float(i), 0.32f, kGold, true);
    }
}

void ScriptMain() {
    g_scan = new (g_scannerStorage) scan::Scanner();
    g_scan->SetStrides(g_cfg.strides);
    g_scan->SetMaxRegionBytes(uint64_t(g_cfg.maxRegionMB) << 20);
    g_scan->SetCandidateCap(size_t(g_cfg.candidateCap));
    g_savedLayout = LoadLayout();
    if (g_savedLayout.encoding >= 0) {
        g_scan->SetKnownLayout(g_savedLayout);
        Log("Loaded learned layout: %s", scan::EncodingName(g_savedLayout.encoding).c_str());
    }
    {   // never scan this script's own stack (it holds copies of your cards)
        MEMORY_BASIC_INFORMATION mbi;
        NT_TIB* tib = reinterpret_cast<NT_TIB*>(NtCurrentTeb());
        if (VirtualQuery(&mbi, &mbi, sizeof mbi))
            g_scan->AddExcludeRange(uintptr_t(mbi.AllocationBase), uintptr_t(tib->StackBase));
    }
    Log("Script running. Menu key 0x%X", g_cfg.menuKey);
    for (;;) {
        Tick();
        shv::G().scriptWait(0);
    }
}

} // namespace

BOOL APIENTRY DllMain(HMODULE h, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = h;
        DisableThreadLibraryCalls(h);
        char path[MAX_PATH];
        GetModuleFileNameA(h, path, MAX_PATH);
        char* dot = strrchr(path, '.');
        if (dot) *dot = 0;
        snprintf(g_iniPath, sizeof g_iniPath, "%s.ini", path);
        snprintf(g_logPath, sizeof g_logPath, "%s.log", path);
        snprintf(g_cmdPath, sizeof g_cmdPath, "%s.cmd", path);
        snprintf(g_statePath, sizeof g_statePath, "%s.state.txt", path);
        LoadConfig();
        const char* err = shv::Bind();
        if (*err) {
            Log("ERROR: %s", err);
            return TRUE;
        }
        shv::G().scriptRegister(h, ScriptMain);
        Log("PokerAssist loaded.");
    } else if (reason == DLL_PROCESS_DETACH) {
        if (shv::G().scriptUnregister) shv::G().scriptUnregister(h);
    }
    return TRUE;
}
