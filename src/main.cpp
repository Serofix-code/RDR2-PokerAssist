// main.cpp - PokerAssist: peek, advisor and auto-win for RDR2 Story Mode poker.
// A ScriptHookRDR2 .asi script. ScriptHookRDR2 only runs in Story Mode.
#include "blackjack.h"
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
// Colours close to the game's own menus: off-white text on black, a parchment tone
// for headings, and the game's dull red / green for losing and winning.
const Col kWhite{232, 228, 218, 255}, kGrey{150, 146, 136, 255}, kGold{214, 196, 150, 255},
    kGreen{132, 178, 104, 255}, kRed{196, 52, 40, 255}, kYellow{218, 190, 120, 255}, kBlue{160, 176, 188, 255};
const Col kAccent = kGold, kBg{0, 0, 0, 185}, kRule{255, 255, 255, 70}, kSelect{255, 255, 255, 34};

// Text goes through the UIDEBUG text natives because they can use the game's
// fonts ($title = the heading font, $body1 = the menu font). `size` is the
// font size; one line is about 0.00105 * size of screen height.
void Text(std::string s, float x, float y, int size, Col c, bool heading = false) {
    for (char& ch : s)
        if (ch == '<' || ch == '>') ch = ' ';
        else if (ch == '~') ch = '-';
    std::string f = "<TEXTFORMAT RIGHTMARGIN='0'><P ALIGN='Left'><FONT FACE='";
    f += heading ? "$title" : "$body1";
    f += "' LETTERSPACING='0' SIZE='" + std::to_string(size) + "'>~s~" + s + "</FONT></P><TEXTFORMAT>";
    shv::BgSetTextColor(c.r, c.g, c.b, c.a);
    shv::BgDisplayText(shv::VarString(f.c_str()), x, y);
}

void Rect(float x, float y, float w, float h, Col c) { shv::DrawRect(x + w / 2, y + h / 2, w, h, c.r, c.g, c.b, c.a); }

// A thin outline box, the way the game marks the selected menu row.
void Outline(float x, float y, float w, float h, Col c) {
    const float t = 0.0012f;
    Rect(x, y, w, t, c);
    Rect(x, y + h - t, w, t, c);
    Rect(x, y, t * 0.5625f, h, c);   // 16:9, so vertical lines need less width
    Rect(x + w - t * 0.5625f, y, t * 0.5625f, h, c);
}
std::string Clip(const std::string& s, size_t n) { return s.size() <= n ? s : s.substr(0, n - 1) + "."; }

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
    int seatRow[6] = {0, 0, 0, 0, 0, 0};  // poker script: row in the game's player list (1 = just above you)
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
            // The game lists players bottom-up at the lower left: you, then the seats
            // counting down from yours (wrapping), skipping empty seats.
            if (s.mySeat >= 0 && s.mySeat < 6) {
                int row = 1;
                for (int k = 1; k < 6; ++k) {
                    int seat = (s.mySeat - k + 6) % 6;
                    for (auto& o : s.opponents)
                        if (o.seat == seat) { f.seatRow[seat] = row++; break; }
                }
            }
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

enum Page { kMain, kCalibrate, kTeach, kSeats, kManual, kAdvanced, kPages };
const char* kPageNames[] = {"", "Calibrate", "Teach", "Seats", "Manual", "Advanced"};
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
    it.value = *v ? "On" : "Off";
    it.enter = [v] { *v = !*v; SaveOptions(); };
    it.lr = [v](int) { *v = !*v; SaveOptions(); };
    return it;
}

Item CardItem(const std::string& label, int* card) {
    Item it;
    it.label = label;
    it.value = IsCard(*card) ? CardName(*card) : "-";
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
    return Action(label, [p] { g_page = p; }, ">");
}

void AddWrapped(std::vector<Item>& items, const std::string& s, Col c = kGrey) {
    for (auto& line : Wrap(s, 44)) items.push_back(Info(line, c));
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
        items.push_back(Toggle("Show cards", &g_cfg.peek));
        items.push_back(Toggle("Advice", &g_cfg.advisor));
        items.push_back(Toggle("Auto-win", &g_cfg.autoWin));
        items.push_back(Toggle("Weaken opponents", &g_cfg.nerf));
        items.push_back(Action("Rig this hand", [] { RigNow(ReadFrame()); }, "F9"));
        Item opp;
        opp.label = "Extra opponents";
        opp.value = std::to_string(g_cfg.extraOpp);
        opp.lr = [](int d) { g_cfg.extraOpp = std::clamp(g_cfg.extraOpp + d, 0, 7); SaveOptions(); };
        items.push_back(opp);
        items.push_back(PageLink("Manual cards", kManual));
        items.push_back(PageLink("Advanced", kAdvanced));
        items.push_back(Action("Close", [] { g_menuOpen = false; }));
        items.push_back(Info(""));
        if (f.fromTable) items.push_back(Info("Reading table data", kGreen));
        else if (f.locked) items.push_back(Info("Reading (calibrated)", kGreen));
        else if (!g_tableProblem.empty()) items.push_back(Info(Clip(g_tableProblem, 44), kRed));
        else items.push_back(Info("Not seated at a table"));
        break;
    }
    case kAdvanced: {
        AddWrapped(items, "Fallback tools for game builds where the table data can't be read.");
        items.push_back(PageLink("Calibrate", kCalibrate));
        items.push_back(PageLink("Teach", kTeach));
        items.push_back(PageLink("Seats", kSeats));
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
        else g_page = (g_page == kCalibrate || g_page == kTeach || g_page == kSeats) ? kAdvanced : kMain;
    }
}

// Menu and HUD are drawn in the style of the game's own menus: black panel, heading
// in the game's title font, a thin rule, and an outline box around the selected row.

float LineH(int size) { return 0.00105f * float(size) + 0.003f; }

void DrawMenu(const std::vector<Item>& items) {
    const float x = 0.02f, y = 0.07f, w = 0.22f, pad = 0.011f;
    const int rowSize = 24;
    const float lh = LineH(rowSize), valX = x + 0.145f, head = 0.052f;
    const int maxRows = 20;
    int sel = g_sel[g_page];
    int first = 0;
    if (int(items.size()) > maxRows) first = std::clamp(sel - maxRows / 2, 0, int(items.size()) - maxRows);
    int rows = std::min(int(items.size()), maxRows);
    float h = head + 0.008f + rows * lh + 0.034f;

    Rect(x, y, w, h, kBg);
    Text(g_page == kMain ? "Poker Assist" : kPageNames[g_page], x + pad, y + 0.008f, 34, kWhite, true);
    Rect(x + pad, y + head - 0.004f, w - 2 * pad, 0.0012f, kRule);

    float yy = y + head + 0.004f;
    for (int i = first; i < first + rows; ++i) {
        const Item& it = items[size_t(i)];
        bool on = i == sel && it.selectable;
        if (on) {
            Rect(x + pad * 0.5f, yy - 0.002f, w - pad, lh, kSelect);
            Outline(x + pad * 0.5f, yy - 0.002f, w - pad, lh, {255, 255, 255, 190});
        }
        Text(it.selectable ? Clip(it.label, 24) : it.label, x + pad, yy, rowSize, on ? kWhite : it.color);
        if (!it.value.empty()) Text(Clip(it.value, 14), valX, yy, rowSize, on ? kWhite : kGrey);
        yy += lh;
    }
    Rect(x + pad, yy + 0.006f, w - 2 * pad, 0.0012f, kRule);
    Text("Arrows / Enter / Backspace", x + pad, yy + 0.011f, 18, kGrey);
    Text("Serofix", x + w - pad - 0.027f, yy + 0.011f, 18, {150, 146, 136, 120});
}

// ------------------------------------------------------------------ overlay
//
// One small panel on the right, under the game's money and wanted display.

struct Hud {
    struct Row { std::string label, value; Col col; int size; bool rule; };
    std::string title = "Poker";
    std::vector<Row> rows;
    void Add(const std::string& label, const std::string& value, Col c = kWhite, int size = 22) {
        rows.push_back({label, value, c, size, false});
    }
    void Rule() { rows.push_back({"", "", kGrey, 0, true}); }
    void Draw() {
        const float x = 0.785f, y = 0.235f, w = 0.195f, pad = 0.010f, head = 0.044f, valX = x + 0.062f;
        float h = head + 0.010f;
        for (auto& r : rows) h += r.rule ? 0.010f : LineH(r.size);
        Rect(x, y, w, h, kBg);
        Text(title, x + pad, y + 0.007f, 28, kWhite, true);
        Rect(x + pad, y + head - 0.004f, w - 2 * pad, 0.0012f, kRule);
        float yy = y + head + 0.002f;
        for (auto& r : rows) {
            if (r.rule) {
                Rect(x + pad, yy + 0.004f, w - 2 * pad, 0.0012f, kRule);
                yy += 0.010f;
                continue;
            }
            float ty = yy + (r.size > 22 ? 0.0f : 0.001f);
            if (!r.label.empty()) Text(r.label, x + pad, yy + 0.002f, 20, kGrey);
            Text(Clip(r.value, r.size > 22 ? 18 : 24), r.label.empty() ? x + pad : valX, ty, r.size, r.col);
            yy += LineH(r.size);
        }
    }
};

std::string Pair(const int c[2]) { return CardStr(c[0]) + " " + CardStr(c[1]); }

void PeekRows(Hud& hud, const Frame& f) {
    hud.Add("You", Pair(f.mine) + "   " + DescribeHand(f.mine, f.board));
    if (f.boardLocated) hud.Add("Board", f.board.empty() ? std::string("-") : CardsStr(f.board));
    else hud.Add("Board", "not located", kGrey);
    if (f.finalBoard.size() == 5 && f.board.size() < 5) {
        std::vector<int> next(f.finalBoard.begin() + std::ptrdiff_t(f.board.size()), f.finalBoard.end());
        hud.Add("Next", CardsStr(next), kBlue);
    }
    if (f.seats.empty() && !f.fromTable) hud.Add("Seats", "not found yet", kGrey);
    for (auto& s : f.seats) {
        if (f.fromTable) break;   // shown next to each player's name instead (DrawSeatCards)
        bool folded = g_folded.count(s.offset) > 0;
        char lbl[24];
        if (f.fromTable) snprintf(lbl, sizeof lbl, "Seat %lld", (long long)s.offset + 1);
        else snprintf(lbl, sizeof lbl, "@%+lld", (long long)s.offset);
        hud.Add(lbl, Pair(s.cards) + "   " + (folded ? std::string("folded") : DescribeHand(s.cards, f.board)),
                folded ? kGrey : kWhite);
    }
}

void AdvisorRows(Hud& hud, const Frame& f) {
    const Advice& a = g_advice;
    if (!a.valid) {
        hud.Add("Advice", g_manual || !f.locked ? "enter cards (Manual)" : "waiting for cards", kGrey);
        return;
    }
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
            if (o > me && beatenBy.empty()) beatenBy = DescribeScore(o);
            if (o == me) tie = true;
        }
        if (!beatenBy.empty()) {
            hud.Add("Play", "Fold", kRed, 28);
            hud.Add("Loses to", beatenBy, kGrey);
        } else if (tie) {
            hud.Add("Play", "Call  (split pot)", kYellow, 28);
        } else {
            hud.Add("Play", "Raise", kGreen, 28);
            hud.Add("Wins with", DescribeScore(me), kGrey);
        }
    } else {
        Col c = kYellow;
        if (a.action.rfind("FOLD", 0) == 0) c = kRed;
        else if (a.action.rfind("RAISE", 0) == 0 || a.action.rfind("ALL IN", 0) == 0) c = kGreen;
        char buf[48];
        snprintf(buf, sizeof buf, "%.0f%%%s", a.equity * 100.0, a.exact ? "  exact" : "");
        hud.Add("Play", a.action, c, 28);
        hud.Add("Hand", a.handName);
        hud.Add("Equity", buf);
        if (!a.outsLabel.empty() && !a.outs.empty()) {
            std::string outs = std::to_string(a.outs.size()) + ":";
            for (size_t i = 0; i < a.outs.size() && i < 6; ++i) outs += " " + CardStr(a.outs[i]);
            hud.Add("Outs", outs, kBlue);
        }
    }
    if (g_cfg.autoWin) {
        if (!f.locked) hud.Add("Auto-win", "no table data", kYellow);
        else if (!f.boardLocated) hud.Add("Auto-win", "board not located", kYellow);
        else hud.Add("Auto-win", g_riggedThisHand ? "done" : "armed", kGreen);
    }
}

void DrawHud(const Frame& f) {
    if (!g_cfg.peek && !g_cfg.advisor) return;
    Hud hud;
    if (!f.locked) {
        if (!g_tableProblem.empty()) hud.Add("Table", g_tableProblem, kRed);
        else if (g_manual && g_cfg.advisor) AdvisorRows(hud, f);
        else hud.Add("Table", "not seated", kGrey);
    } else if (!IsCard(f.mine[0])) {
        hud.Add("Table", "waiting for the deal", kGrey);
    } else {
        if (g_cfg.peek) PeekRows(hud, f);
        if (g_cfg.peek && g_cfg.advisor) hud.Rule();
        if (g_cfg.advisor) AdvisorRows(hud, f);
    }
    hud.Draw();
}

// ------------------------------------------------------------------ blackjack

std::string PlayName(const bj::Plan& p) {
    if (p.hits == 0) return "Stand";
    if (p.dbl) return "Double";
    return p.hits == 1 ? "Hit" : "Hit " + std::to_string(p.hits) + " times";
}

// ------------------------------------------------------------------ cards by the players' names
//
// At a poker table the game lists every player (portrait, name, chips) bottom-up at the
// lower left. Each opponent's hole cards are drawn right next to their own entry, using
// the game's card pictures. Row positions measured by PokerCheat (Evasion3356).

bool RenderSize(int& w, int& h) {
    static HWND wnd = nullptr;
    static int cw = 0, ch = 0;
    static ULONGLONG next = 0;
    ULONGLONG now = GetTickCount64();
    if (now >= next || cw <= 0) {
        next = now + (cw > 0 ? 1000 : 250);
        if (!wnd || !IsWindow(wnd)) {
            wnd = nullptr;
            EnumWindows([](HWND hw, LPARAM lp) -> BOOL {
                DWORD pid = 0;
                GetWindowThreadProcessId(hw, &pid);
                RECT r{}, b{};
                if (pid != GetCurrentProcessId() || !IsWindowVisible(hw) || !GetClientRect(hw, &r)) return TRUE;
                HWND& best = *reinterpret_cast<HWND*>(lp);
                if (!best || !GetClientRect(best, &b) || r.right * r.bottom > b.right * b.bottom) best = hw;
                return TRUE;
            }, reinterpret_cast<LPARAM>(&wnd));
        }
        RECT r{};
        if (wnd && GetClientRect(wnd, &r) && r.right > 0 && r.bottom > 0) { cw = r.right; ch = r.bottom; }
    }
    w = cw; h = ch;
    return cw > 0;
}

float AspectScale() {   // 1 at 16:9, larger on narrower screens
    int w = 0, h = 0;
    return RenderSize(w, h) ? (16.0f / 9.0f) * float(h) / float(w) : 1.0f;
}

const char* CardSetDict() {
    static const char* sets[] = {"card_set_1", "card_set_2", "card_set_3", "card_set_4",
                                 "card_set_5", "card_set_6", "card_set_7", "card_set_8"};
    for (const char* d : sets)
        if (shv::TxdLoaded(d)) return d;
    shv::RequestTxd("card_set_1");
    return nullptr;
}

std::string CardTexture(int card) {   // "HEARTS_A", "CLUBS_10"
    static const char* suits[] = {"CLUBS_", "DIAMONDS_", "HEARTS_", "SPADES_"};   // poker::card suit order c,d,h,s
    static const char* ranks[] = {"2", "3", "4", "5", "6", "7", "8", "9", "10", "J", "Q", "K", "A"};
    return std::string(suits[card % 4]) + ranks[card / 4];
}

void DrawSeatCards(const Frame& f) {
    if (!f.fromTable || !g_cfg.peek || f.seats.empty()) return;
    const char* dict = CardSetDict();
    if (!dict) return;
    const float a = AspectScale();
    const float baseX = 0.18f, baseY = 0.83f + 0.117f * (a - 1.0f), stepY = -0.0915f;
    const float w = 0.02f * a, h = 0.045f, gap = 0.02f * a;

    bool predict = f.finalBoard.size() == 5 && IsCard(f.mine[0]) && IsCard(f.mine[1]);
    uint32_t me = 0;
    auto score = [&](const int hc[2]) {
        int c[7] = {hc[0], hc[1]};
        for (int i = 0; i < 5; ++i) c[2 + i] = f.finalBoard[size_t(i)];
        return Evaluate(c, 7);
    };
    if (predict) me = score(f.mine);

    shv::SetDrawOrder(7);
    for (auto& s : f.seats) {
        int seat = int(s.offset);
        if (seat < 0 || seat >= 6 || f.seatRow[seat] == 0 || g_folded.count(s.offset)) continue;
        float y = baseY + float(f.seatRow[seat] - 1) * stepY;
        for (int i = 0; i < 2; ++i) shv::DrawSprite(dict, CardTexture(s.cards[i]).c_str(), baseX + gap * float(i), y, w, h);
        // Their hand, and whether it beats yours by the river.
        std::string label = DescribeHand(s.cards, f.board);
        Col c = kWhite;
        if (predict) {
            uint32_t o = score(s.cards);
            c = o > me ? kRed : o == me ? kYellow : kGreen;
        }
        Text(label, baseX + gap + w / 2 + 0.006f, y - 0.011f, 20, c);
    }
    shv::SetDrawOrder(1);
}

void DrawBlackjack(const bj::Snapshot& s) {
    if (!g_cfg.peek && !g_cfg.advisor) return;
    Hud hud;
    hud.title = "Blackjack";
    if (!s.layoutOk) {
        hud.Add("Table", s.problem, kRed);
        hud.Draw();
        return;
    }
    if (s.dealer.size() < 2) {
        hud.Add("Table", "waiting for the deal", kGrey);
        hud.Draw();
        return;
    }
    if (g_cfg.peek) {
        if (s.dealer.size() == 2) {   // hole card still face down
            hud.Add("Dealer", CardStr(s.dealer[1]));
            hud.Add("Hidden", CardStr(s.dealer[0]) + "  (" + std::to_string(bj::Score(s.dealer).value) + ")", kGold);
        } else {
            hud.Add("Dealer", bj::Describe(s.dealer));
        }
        if (s.mySeat >= 0 && s.mySeat < bj::kSeatCount)
            for (size_t h = 0; h < s.seats[s.mySeat].hands.size(); ++h)
                hud.Add(h ? "Split" : "You", bj::Describe(s.seats[s.mySeat].hands[h]));
        std::vector<int> next(s.upcoming.begin(), s.upcoming.begin() + std::ptrdiff_t(std::min<size_t>(4, s.upcoming.size())));
        if (!next.empty()) hud.Add("Next", CardsStr(next), kBlue);
    }
    if (g_cfg.advisor) {
        if (g_cfg.peek) hud.Rule();
        bj::Plan p = bj::BestPlay(s);
        if (p.valid) {
            // Before your turn it's a plan: the players ahead of you may still change the cards you get.
            Col c = p.outcome > 0 ? kGreen : p.outcome == 0 ? kYellow : kRed;
            hud.Add(s.myTurn ? "Play" : "Plan", PlayName(p), c, 28);
            std::string res = "you " + std::to_string(p.mine) + ", dealer " +
                              (p.dealer > 21 ? std::string("busts") : std::to_string(p.dealer));
            std::string label = p.outcome > 0 ? "Wins" : p.outcome == 0 ? "Push" : "Loses";
            if (!p.exact) label += "?";
            hud.Add(label, res, kGrey);
        } else {
            hud.Add("Play", s.myDone ? "hand finished" : "wait for your turn", kGrey);
        }
        if (g_cfg.autoWin) hud.Add("Auto-win", "on", kGreen);
    }
    hud.Draw();
}

void RigBlackjack(uint64_t* stack, uint32_t slots, bool quietIfWinning) {
    std::string note;
    bool ok = bj::RigStack(stack, slots, GetTickCount64(), 4000, note);
    if (quietIfWinning && note.rfind("already", 0) == 0) return;
    Toast(ok ? "Blackjack: " + note : "Can't rig: " + note);
}

void DrawToast() {
    if (GetTickCount() >= g_toastUntil) return;
    auto lines = Wrap(g_toast, 64);
    size_t longest = 0;
    for (auto& l : lines) longest = std::max(longest, l.size());
    const float lh = LineH(22);
    float w = std::min(0.42f, 0.026f + 0.0056f * float(longest));
    float h = 0.014f + lh * float(lines.size());
    float x = 0.5f - w / 2, y = 0.03f;
    Rect(x, y, w, h, kBg);
    for (size_t i = 0; i < lines.size(); ++i) Text(lines[i], x + 0.012f, y + 0.006f + lh * float(i), 22, kWhite);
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
    // Blackjack: when bjack_sp is running it gets the panel and F9 instead of poker.
    static const uint32_t bjHash = ptable::Joaat("bjack_sp");
    uint32_t bjSlots = 0;
    std::string bjError;
    uint64_t* bjStack = ptable::FindScriptStack(bjHash, bjSlots, bjError);
    bj::Snapshot bjSnap;
    if (bjStack) {
        bjSnap = bj::ReadStack(bjStack, bjSlots);
        // Auto-win: once per hand you play, right when your turn starts.
        static std::string lastRigKey;
        if (g_cfg.autoWin && bjSnap.myTurn) {
            std::string key = CardsStr(bjSnap.dealer) + "|" + std::to_string(bjSnap.myHand) + "|" +
                              CardsStr(bjSnap.seats[bjSnap.mySeat].hands[size_t(bjSnap.myHand)]);
            if (key != lastRigKey) {
                lastRigKey = key;
                RigBlackjack(bjStack, bjSlots, true);
                bjSnap = bj::ReadStack(bjStack, bjSlots);
                lastRigKey = CardsStr(bjSnap.dealer) + "|" + std::to_string(bjSnap.myHand) + "|" +
                             CardsStr(bjSnap.seats[bjSnap.mySeat].hands[size_t(bjSnap.myHand)]);
            }
        }
    }

    if (Pressed(g_cfg.rigKey)) {
        if (bjStack) { RigBlackjack(bjStack, bjSlots, false); bjSnap = bj::ReadStack(bjStack, bjSlots); }
        else { RigNow(f); f = ReadFrame(); }
    }

    PollCommands();
    f = ReadFrame();
    UpdateAdvice(f);
    WriteState(f);

    if (bjStack) DrawBlackjack(bjSnap);
    else { DrawHud(f); DrawSeatCards(f); }

    if (g_menuOpen) {
        std::vector<Item> items = BuildPage(f);
        MenuInput(items);
        if (g_menuOpen) DrawMenu(BuildPage(f));
    }
    DrawToast();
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
