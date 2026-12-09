// Commands and hotkeys for macro pads and scripts.
//
// The panel's "Dim now" and "Displays off" buttons, a relative brightness step and the master
// switch are also reachable from outside the panel, two ways:
//
//   IdleDimmer.exe --dim-now | --displays-off | --brightness-down | --brightness-up | --toggle
//       forwarded to the running tray copy as kCommand (never starts a second resident copy)
//   settings.ini  HotkeyDimNow= ... HotkeyToggle=
//       opt-in global hotkeys, registered with RegisterHotKey on the main window
//
// Both routes land on the same command id, so a hotkey and a script cannot behave differently.
//
// Everything in this header is pure - text in, numbers out, no Win32 calls - so --self-test can
// pin the hotkey grammar and the step maths the way Flyout.h and DdcBrightness.h are pinned.
#pragma once
#include <windows.h>

namespace commands {

// Command ids carried in kCommand's wParam and used as the RegisterHotKey ids. 0 is never a
// command, so an unset value cannot run anything.
enum Command : UINT {
    kNone = 0,
    kDimNow = 1,
    kDisplaysOff = 2,
    kBrightnessDown = 3,
    kBrightnessUp = 4,
    kToggle = 5,
};
constexpr int kCount = 5;
// Index i (0..kCount-1) is command i+1. One table for the ini key, the CLI flag and the log name.
inline const char* IniKey(int index) {
    static const char* keys[kCount] = {"HotkeyDimNow", "HotkeyDisplaysOff", "HotkeyBrightnessDown",
                                       "HotkeyBrightnessUp", "HotkeyToggle"};
    return (index >= 0 && index < kCount) ? keys[index] : "";
}
inline const wchar_t* Flag(int index) {
    static const wchar_t* flags[kCount] = {L"--dim-now", L"--displays-off", L"--brightness-down",
                                           L"--brightness-up", L"--toggle"};
    return (index >= 0 && index < kCount) ? flags[index] : L"";
}

// Longest hotkey text kept from settings.ini, including the terminating NUL. "Ctrl+Alt+Shift+Win+F24"
// is 22 characters, so 32 leaves room for spaces around the plus signs.
constexpr int kHotkeyText = 32;

// Brightness step in points (percent of each display's own range). Default 10, as the panel has
// no step of its own to inherit.
constexpr DWORD kDefaultStep = 10;
inline DWORD ClampStep(long step) { return step < 1 ? 1 : (step > 50 ? 50 : (DWORD)step); }

// Pure: one relative step from a display's own current level, clamped to 0..100 and to the
// range the display reports. Each display steps from where IT is, so two monitors at 30 and 80
// go to 20 and 70 - never both to one level.
inline DWORD StepLevel(DWORD current, DWORD step, bool up, DWORD low = 0, DWORD high = 100) {
    if (high > 100 || high == 0) high = 100;
    if (low > high) low = 0;
    long value = (long)current + (up ? (long)step : -(long)step);
    if (value < (long)low) value = (long)low;
    if (value > (long)high) value = (long)high;
    return (DWORD)value;
}

struct Hotkey {
    UINT mods;   // MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_WIN; MOD_NOREPEAT is added at registration
    UINT vk;
};

inline char Lower(char c) { return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c; }
inline bool TokenIs(const char* text, int len, const char* word) {
    int i = 0;
    for (; i < len && word[i]; i++) if (Lower(text[i]) != word[i]) return false;
    return i == len && word[i] == 0;
}

// Pure: "F13", "Ctrl+F14", "Win+Shift+F24", "ctrl + alt + d" -> modifiers + virtual key.
//
// Grammar: zero or more modifiers (Ctrl/Control, Alt, Shift, Win/Windows, any case), then exactly
// one key, joined by '+', spaces allowed around each part. Keys: F1-F24, A-Z, 0-9.
// Rejected, so a typo never registers something the user did not mean:
//   - empty text, an empty part ("Ctrl++F1", "+F1", "F1+"), a repeated modifier
//   - a modifier with no key ("Ctrl+Alt"), two keys ("F1+F2"), an unknown name ("F25", "Hyper")
//   - a letter or digit with no Ctrl, Alt or Win: a global "D" or "Shift+D" would swallow that
//     character from every program's typing. F-keys need no modifier; F13-F24 exist on no
//     ordinary keyboard, which is why macro pads send them.
inline bool ParseHotkey(const char* text, Hotkey& out) {
    out.mods = 0; out.vk = 0;
    if (!text) return false;
    UINT mods = 0, vk = 0;
    bool keyIsCharacter = false;
    const char* p = text;
    for (;;) {
        const char* start = p;
        while (*p && *p != '+') p++;
        int first = 0, last = (int)(p - start);
        while (first < last && (start[first] == ' ' || start[first] == '\t')) first++;
        while (last > first && (start[last - 1] == ' ' || start[last - 1] == '\t')) last--;
        const char* token = start + first;
        int len = last - first;
        if (len <= 0) return false;      // empty text or empty part
        if (vk) return false;            // anything after the key
        UINT mod = 0;
        if (TokenIs(token, len, "ctrl") || TokenIs(token, len, "control")) mod = MOD_CONTROL;
        else if (TokenIs(token, len, "alt")) mod = MOD_ALT;
        else if (TokenIs(token, len, "shift")) mod = MOD_SHIFT;
        else if (TokenIs(token, len, "win") || TokenIs(token, len, "windows")) mod = MOD_WIN;
        if (mod) {
            if (mods & mod) return false;
            mods |= mod;
        } else if (len == 1 && Lower(token[0]) >= 'a' && Lower(token[0]) <= 'z') {
            vk = (UINT)('A' + (Lower(token[0]) - 'a'));
            keyIsCharacter = true;
        } else if (len == 1 && token[0] >= '0' && token[0] <= '9') {
            vk = (UINT)token[0];
            keyIsCharacter = true;
        } else if ((len == 2 || len == 3) && Lower(token[0]) == 'f') {
            int n = 0;
            for (int i = 1; i < len; i++) {
                if (token[i] < '0' || token[i] > '9') return false;
                n = n * 10 + (token[i] - '0');
            }
            if (token[1] == '0' || n < 1 || n > 24) return false;   // "F0", "F01", "F25"
            vk = (UINT)(VK_F1 + n - 1);
        } else {
            return false;
        }
        if (!*p) break;
        p++;   // past '+'
    }
    if (!vk) return false;
    if (keyIsCharacter && !(mods & (MOD_CONTROL | MOD_ALT | MOD_WIN))) return false;
    out.mods = mods; out.vk = vk;
    return true;
}

// Pure: the argument of --input, "<monitor>:<source>". Monitor is 1-based, as --diagnose lists
// them ("Monitor 1"), and comes back 0-based. Source is decimal or 0x-hex, 1..0xFFFF. Leading
// spaces are skipped and the argument ends at a space or the end of the command line.
inline bool ParseInputArg(const wchar_t* text, int& monitor, DWORD& source) {
    monitor = -1; source = 0;
    if (!text) return false;
    while (*text == L' ' || *text == L'	') text++;
    long m = 0;
    int digits = 0;
    for (; *text >= L'0' && *text <= L'9'; text++, digits++) {
        m = m * 10 + (*text - L'0');
        if (m > 99) return false;
    }
    if (!digits || m < 1 || *text != L':') return false;
    text++;
    unsigned long v = 0;
    digits = 0;
    if (text[0] == L'0' && (text[1] == L'x' || text[1] == L'X')) {
        for (text += 2; ; text++, digits++) {
            wchar_t c = *text;
            int d = (c >= L'0' && c <= L'9') ? c - L'0' : (c >= L'a' && c <= L'f') ? c - L'a' + 10 :
                    (c >= L'A' && c <= L'F') ? c - L'A' + 10 : -1;
            if (d < 0) break;
            v = v * 16 + (unsigned long)d;
            if (v > 0xFFFF) return false;
        }
    } else {
        for (; *text >= L'0' && *text <= L'9'; text++, digits++) {
            v = v * 10 + (unsigned long)(*text - L'0');
            if (v > 0xFFFF) return false;
        }
    }
    if (!digits || v == 0 || (*text && *text != L' ' && *text != L'	')) return false;
    monitor = (int)m - 1;
    source = (DWORD)v;
    return true;
}

// Pure-logic checks, run from --self-test. `checkCount` receives the number of assertions so the
// reported total grows with them, the same contract as ddc::Checks.
inline bool Checks(int* checkCount = nullptr) {
    int n = 0;
    bool ok = true;
    auto check = [&](bool value) { n++; ok = ok && value; };
    Hotkey h;
    // The spec's cases.
    check(ParseHotkey("F13", h) && h.vk == VK_F13 && h.mods == 0);
    check(ParseHotkey("Ctrl+F14", h) && h.vk == VK_F14 && h.mods == MOD_CONTROL);
    check(ParseHotkey("Win+Shift+F24", h) && h.vk == VK_F24 && h.mods == (MOD_WIN | MOD_SHIFT));
    check(!ParseHotkey("Ctrl+Banana", h) && h.vk == 0 && h.mods == 0);   // rejected cleanly
    // Case, spacing, aliases, every modifier at once.
    check(ParseHotkey("ctrl + alt + d", h) && h.vk == 'D' && h.mods == (MOD_CONTROL | MOD_ALT));
    check(ParseHotkey("Control+Windows+Alt+Shift+F1", h) && h.vk == VK_F1 &&
          h.mods == (MOD_CONTROL | MOD_WIN | MOD_ALT | MOD_SHIFT));
    check(ParseHotkey("Alt+7", h) && h.vk == '7' && h.mods == MOD_ALT);
    check(ParseHotkey("f9", h) && h.vk == VK_F9);
    // Malformed text.
    check(!ParseHotkey("", h));
    check(!ParseHotkey("   ", h));
    check(!ParseHotkey(nullptr, h));
    check(!ParseHotkey("Ctrl++F1", h));
    check(!ParseHotkey("+F1", h));
    check(!ParseHotkey("F1+", h));
    check(!ParseHotkey("Ctrl+Ctrl+F1", h));
    check(!ParseHotkey("Ctrl+Alt", h));
    check(!ParseHotkey("F1+F2", h));
    check(!ParseHotkey("F1+Ctrl", h));                  // modifiers come first
    check(!ParseHotkey("F25", h) && !ParseHotkey("F0", h) && !ParseHotkey("F01", h));
    // Bare characters would swallow typing; Shift alone does not make them safe.
    check(!ParseHotkey("D", h));
    check(!ParseHotkey("Shift+D", h));
    check(!ParseHotkey("5", h));
    // Step maths: relative, clamped, never flattens.
    check(StepLevel(50, 10, false) == 40 && StepLevel(50, 10, true) == 60);
    check(StepLevel(5, 10, false) == 0);                // floor at 0
    check(StepLevel(95, 10, true) == 100);              // ceiling at 100
    check(StepLevel(0, 10, false) == 0 && StepLevel(100, 10, true) == 100);
    check(StepLevel(30, 10, false) == 20 && StepLevel(80, 10, false) == 70);   // two displays stay apart
    check(StepLevel(50, 25, true) == 75);               // step size comes from settings
    check(StepLevel(50, 10, false, 45, 100) == 45);     // a display's own reported floor
    check(StepLevel(50, 10, true, 0, 55) == 55);        // ... and ceiling
    check(StepLevel(50, 10, true, 0, 0) == 60);         // no reported range: 0..100
    check(StepLevel(50, 10, true, 0, 400) == 60);       // an out-of-spec range still caps at 100
    check(ClampStep(0) == 1 && ClampStep(-3) == 1 && ClampStep(10) == 10 && ClampStep(99) == 50);
    // --input arguments.
    int mon = 0; DWORD src = 0;
    check(ParseInputArg(L" 1:0x0F", mon, src) && mon == 0 && src == 0x0F);
    check(ParseInputArg(L"2:17 --other", mon, src) && mon == 1 && src == 17);
    check(ParseInputArg(L"3:0x11", mon, src) && mon == 2 && src == 0x11);
    check(!ParseInputArg(L"0:0x0F", mon, src) && mon == -1);   // monitors count from 1
    check(!ParseInputArg(L"1:", mon, src) && !ParseInputArg(L"1:0x", mon, src) && !ParseInputArg(L"1:0", mon, src));
    check(!ParseInputArg(L"1-0x0F", mon, src) && !ParseInputArg(L":15", mon, src) && !ParseInputArg(L"", mon, src));
    check(!ParseInputArg(L"1:0x0G", mon, src) && !ParseInputArg(L"1:0x10000", mon, src) && !ParseInputArg(nullptr, mon, src));
    // Table integrity: every command has a key and a flag, and ids are index + 1.
    for (int i = 0; i < kCount; i++) check(IniKey(i)[0] && Flag(i)[0]);
    check(kDimNow == 1 && kToggle == (UINT)kCount);
    if (checkCount) *checkCount = n;
    return ok;
}

}  // namespace commands
