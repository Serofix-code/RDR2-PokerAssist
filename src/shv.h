// shv.h - minimal ScriptHookRDR2 binding.
//
// Instead of linking ScriptHookRDR2.lib from the SDK, the exports are looked up
// at runtime from ScriptHookRDR2.dll (same C++ signatures as the SDK's main.h),
// so the mod builds with nothing but Visual Studio.
#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace shv {

using ScriptMainFn = void (*)();

struct Api {
    void (*scriptRegister)(HMODULE, ScriptMainFn) = nullptr;
    void (*scriptUnregister)(HMODULE) = nullptr;
    void (*scriptWait)(DWORD) = nullptr;
    void (*nativeInit)(uint64_t) = nullptr;
    void (*nativePush64)(uint64_t) = nullptr;
    uint64_t* (*nativeCall)() = nullptr;
};

inline Api& G() {
    static Api api;
    return api;
}

// Returns an empty string on success, otherwise what is missing.
inline const char* Bind() {
    HMODULE h = GetModuleHandleA("ScriptHookRDR2.dll");
    if (!h) h = LoadLibraryA("ScriptHookRDR2.dll");
    if (!h) return "ScriptHookRDR2.dll is not installed next to RDR2.exe";
    Api& a = G();
    a.scriptRegister = reinterpret_cast<decltype(a.scriptRegister)>(
        GetProcAddress(h, "?scriptRegister@@YAXPEAUHINSTANCE__@@P6AXXZ@Z"));
    a.scriptUnregister = reinterpret_cast<decltype(a.scriptUnregister)>(
        GetProcAddress(h, "?scriptUnregister@@YAXPEAUHINSTANCE__@@@Z"));
    a.scriptWait = reinterpret_cast<decltype(a.scriptWait)>(GetProcAddress(h, "?scriptWait@@YAXK@Z"));
    a.nativeInit = reinterpret_cast<decltype(a.nativeInit)>(GetProcAddress(h, "?nativeInit@@YAX_K@Z"));
    a.nativePush64 = reinterpret_cast<decltype(a.nativePush64)>(GetProcAddress(h, "?nativePush64@@YAX_K@Z"));
    a.nativeCall = reinterpret_cast<decltype(a.nativeCall)>(GetProcAddress(h, "?nativeCall@@YAPEA_KXZ"));
    if (!a.scriptRegister || !a.scriptWait || !a.nativeInit || !a.nativePush64 || !a.nativeCall)
        return "ScriptHookRDR2.dll found but its exports don't match (outdated ScriptHookRDR2?)";
    return "";
}

template <class T>
inline void Push(T v) {
    static_assert(sizeof(T) <= 8, "native argument too large");
    uint64_t x = 0;
    memcpy(&x, &v, sizeof(T));
    G().nativePush64(x);
}

template <class R, class... A>
inline R Invoke(uint64_t hash, A... args) {
    G().nativeInit(hash);
    (Push(args), ...);
    uint64_t* res = G().nativeCall();
    if constexpr (std::is_void_v<R>) {
        (void)res;
    } else {
        R r;
        memcpy(&r, res, sizeof(R));
        return r;
    }
}

// ---- the few natives this mod uses (RDR2 native hashes)
inline const char* VarString(const char* s) {                       // MISC::VAR_STRING
    return Invoke<const char*>(0xFA925AC00EB830B9ull, 10, "LITERAL_STRING", s);
}
inline void SetTextScale(float a, float b) { Invoke<void>(0x4170B650590B3B00ull, a, b); }
inline void SetTextColor(int r, int g, int b, int a) { Invoke<void>(0x50A41AD966910F03ull, r, g, b, a); }
inline void SetTextCentre(bool c) { Invoke<void>(0xBE5261939FBECB8Cull, c); }
inline void DisplayText(const char* s, float x, float y) { Invoke<void>(0xD79334A4BB99BAD1ull, s, x, y); }
// UIDEBUG text: draws HTML-ish formatted text in the game's own fonts (<FONT FACE='$title'>).
inline void BgSetTextColor(int r, int g, int b, int a) { Invoke<void>(0x16FA5CE47F184F1Eull, r, g, b, a); }
inline void BgDisplayText(const char* s, float x, float y) { Invoke<void>(0x16794E044C9EFB58ull, s, x, y); }
// Sprites from a streamed texture dictionary (the game's own card pictures live in card_set_N).
inline void RequestTxd(const char* d) { Invoke<void>(0xC1BA29DF5631B0F8ull, d, false); }
inline bool TxdLoaded(const char* d) { return Invoke<int>(0x54D6900929CCF162ull, d) != 0; }
inline void SetDrawOrder(int order) { Invoke<void>(0xCFCC78391C8B3814ull, order); }
inline void DrawSprite(const char* dict, const char* name, float x, float y, float w, float h, int a = 255) {
    Invoke<void>(0xC9884ECADE94CB34ull, dict, name, x, y, w, h, 0.0f, 255, 255, 255, a, false);
}
inline void DrawRect(float x, float y, float w, float h, int r, int g, int b, int a) {
    Invoke<void>(0x405224591DF02025ull, x, y, w, h, r, g, b, a, false, false);
}

} // namespace shv
