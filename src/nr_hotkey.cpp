// AMS2 NR Hotkey: a ReShade 6.8 add-on that switches DLSS 5 neural rendering
// (the dlss5-bridge add-on) on and off with an in-game shortcut, and shows
// "NR: on" / "NR: off" on the centre screen for a moment.
//
// It does what tools\toggle-nr.ps1 does: it flips stage= in
// <AMS2>\dlss5-bridge.cfg (0 = off, anything else = on), which the bridge
// re-reads about once a second.
//
// The bridge only hooks ReShade if stage isn't 0 when it loads ("not registering
// for ReShade events: stage=0"), and then no later toggle works. This add-on loads
// first (alphabetical order), so if NR was left off it writes stage=3 at load and
// puts 0 back at the first present, once the bridge has hooked in.
//
// Settings: <AMS2>\ams2-nr-hotkey.ini, re-read about once a second:
//   [hotkey]
//   Hotkey=Ctrl+Shift+N   ; toggles on/off
//   HotkeyOn=             ; optional: straight to on
//   HotkeyOff=            ; optional: straight to off
//   OsdSeconds=2          ; 0 = no on-screen text
//   OnStage=3             ; stage= written for "on"
//   [antialiasing]        ; AMS2's own AA for NR on / NR off (see aa_profile.h)
// AMS2 only reads its AA settings at launch, so after a switch they apply from the
// next start. They are written at each switch and again when the game closes.
// Log: ReShade.log (lines start with "AMS2 NR Hotkey").
//
// Cost per frame: a handful of GetAsyncKeyState calls in the present event.

#define NOMINMAX
#define _CRT_SECURE_NO_WARNINGS
#include <Windows.h>
#include <cstdio>
#include <string>
#include "reshade.hpp"
#include "hotkey_text.h"
#include "aa_profile.h"
#define OSD_CLASS_NAME L"ams2_nr_osd"
#include "osd.h"

using namespace reshade::api;

extern "C" __declspec(dllexport) const char *NAME = "AMS2 NR Hotkey";
extern "C" __declspec(dllexport) const char *DESCRIPTION =
    "Shortcut (Ctrl+Shift+N by default, set in ams2-nr-hotkey.ini) that turns DLSS 5 NR on/off, with on-screen text.";

namespace
{
std::wstring g_dir;          // game folder (ends with '\')
std::wstring g_ini, g_cfg;
std::wstring g_gfx;          // AMS2's graphicsconfigdx11.xml
bool g_launchNr = false;     // NR state the game was started with = AA settings in use
FILETIME g_iniTime = {};
DWORD g_lastCheck = 0;
bool g_iniLoaded = false;

HotkeyDef g_hkToggle = {0x4E, true, true, false};
HotkeyDef g_hkOn = {0, false, false, false};
HotkeyDef g_hkOff = {0, false, false, false};
bool g_downToggle = false, g_downOn = false, g_downOff = false;
double g_osdSeconds = 2.0;
int g_onStage = 3;
bool g_restoreOff = false;    // NR was off at launch: switch it back off at the first present

void logf(reshade::log::level lvl, const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    reshade::log::message(lvl, buf);
}

const wchar_t kDefaultIni[] =
    L"; AMS2 NR Hotkey settings. Re-read about once a second while AMS2 runs.\r\n"
    L"; Keep comments on their own lines.\r\n"
    L"[hotkey]\r\n"
    L"; Write shortcuts like Ctrl+Shift+N, Alt+F9, F10, Ctrl+Num1, Shift+PageUp. Empty or none = no shortcut.\r\n"
    L"; Modifiers must match exactly: Ctrl+Shift+N doesn't fire on Ctrl+Alt+Shift+N.\r\n"
    L"; Key names: A-Z, 0-9, F1-F24, Num0-Num9, NumPlus, NumMinus, Insert, Delete, Home, End,\r\n"
    L"; PageUp, PageDown, Up, Down, Left, Right, Space, Pause, Minus, Equals, Comma, Period,\r\n"
    L"; Slash, Semicolon, Quote, LeftBracket, RightBracket, Backslash, Backquote, or a key code (0x4E).\r\n"
    L"; Turns DLSS 5 neural rendering on/off:\r\n"
    L"Hotkey=Ctrl+Shift+N\r\n"
    L"; Straight to on / off:\r\n"
    L"HotkeyOn=\r\n"
    L"HotkeyOff=\r\n"
    L"; Seconds the text \"NR: on\" / \"NR: off\" stays on the centre screen. 0 = no text.\r\n"
    L"OsdSeconds=2\r\n"
    L"; dlss5-bridge stage= written for \"on\" (3 = NR). Off is always 0.\r\n"
    L"OnStage=3\r\n"
    L"\r\n"
    L"[antialiasing]\r\n"
    L"; AMS2's own anti-aliasing, written to graphicsconfigdx11.xml to match NR on/off.\r\n"
    L"; AMS2 reads it at launch, so after switching NR it applies the next time you start the game.\r\n"
    L"; These replace what you pick for these four in AMS2's menu. Manage=0 leaves the game's settings alone.\r\n"
    L"Manage=1\r\n"
    L"NrOn_SuperSampling=0\r\n"
    L"NrOn_SmaaFxaa=0\r\n"
    L"NrOn_Msaa=0\r\n"
    L"NrOn_TemporalAA=0\r\n"
    L"NrOff_SuperSampling=3\r\n"
    L"NrOff_SmaaFxaa=3\r\n"
    L"NrOff_Msaa=0\r\n"
    L"NrOff_TemporalAA=0\r\n";

HotkeyDef ReadHotkey(const wchar_t *key, const wchar_t *def, std::string &problems)
{
    wchar_t buf[96];
    GetPrivateProfileStringW(L"hotkey", key, def, buf, 96, g_ini.c_str());
    HotkeyDef h = {0, false, false, false};
    if (!ParseHotkey(buf, &h))
    {
        char note[128];
        _snprintf_s(note, sizeof(note), _TRUNCATE, " %ls=%ls", key, buf);
        problems += note;
        ParseHotkey(def, &h);
    }
    return h;
}

void ReloadIniIfChanged()
{
    DWORD now = GetTickCount();
    if (g_iniLoaded && now - g_lastCheck < 1000)
        return;
    g_lastCheck = now;
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(g_ini.c_str(), GetFileExInfoStandard, &fa))
    {
        // First run: write the defaults so there is something to edit.
        HANDLE f = CreateFileW(g_ini.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE)
        {
            std::string utf8;
            for (const wchar_t *p = kDefaultIni; *p; ++p)
                utf8 += (char)*p;   // ASCII only
            DWORD w = 0;
            WriteFile(f, utf8.data(), (DWORD)utf8.size(), &w, nullptr);
            CloseHandle(f);
            logf(reshade::log::level::info, "AMS2 NR Hotkey: wrote default settings to %ls", g_ini.c_str());
        }
        if (!GetFileAttributesExW(g_ini.c_str(), GetFileExInfoStandard, &fa))
        {
            g_iniLoaded = true;   // keep the built-in defaults
            return;
        }
    }
    if (g_iniLoaded && CompareFileTime(&fa.ftLastWriteTime, &g_iniTime) == 0)
        return;
    g_iniTime = fa.ftLastWriteTime;
    std::string problems;
    g_hkToggle = ReadHotkey(L"Hotkey", L"Ctrl+Shift+N", problems);
    g_hkOn = ReadHotkey(L"HotkeyOn", L"", problems);
    g_hkOff = ReadHotkey(L"HotkeyOff", L"", problems);
    wchar_t buf[32];
    GetPrivateProfileStringW(L"hotkey", L"OsdSeconds", L"2", buf, 32, g_ini.c_str());
    g_osdSeconds = _wtof(buf);
    g_onStage = (int)GetPrivateProfileIntW(L"hotkey", L"OnStage", 3, g_ini.c_str());
    if (g_onStage <= 0)
        g_onStage = 3;
    char t[64], on[64], off[64];
    HotkeyName(g_hkToggle, t, sizeof(t));
    HotkeyName(g_hkOn, on, sizeof(on));
    HotkeyName(g_hkOff, off, sizeof(off));
    logf(reshade::log::level::info, "AMS2 NR Hotkey: %s settings: toggle %s, on %s, off %s, on-screen text %.1f s, on = stage=%d",
         g_iniLoaded ? "changed" : "loaded", t, on, off, g_osdSeconds, g_onStage);
    if (!problems.empty())
        logf(reshade::log::level::warning,
             "AMS2 NR Hotkey: couldn't read these shortcuts, kept the defaults:%s (write them like Ctrl+Shift+N, Alt+F9, F10, Num1)",
             problems.c_str());
    g_iniLoaded = true;
}

bool ReadFileText(const std::wstring &path, std::string &out)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz;
    bool ok = GetFileSizeEx(f, &sz) && sz.QuadPart < (1 << 20);
    if (ok)
    {
        out.resize((size_t)sz.QuadPart);
        DWORD r = 0;
        ok = out.empty() || (ReadFile(f, &out[0], (DWORD)out.size(), &r, nullptr) && r == out.size());
    }
    CloseHandle(f);
    return ok;
}

// Finds the "stage=" line; returns its value (or -1) and the value's position/length.
int FindStage(const std::string &s, size_t &valPos, size_t &valLen)
{
    size_t pos = 0;
    while (pos < s.size())
    {
        size_t eol = s.find('\n', pos);
        if (eol == std::string::npos)
            eol = s.size();
        if (s.compare(pos, 6, "stage=") == 0)
        {
            valPos = pos + 6;
            size_t e = valPos;
            while (e < eol && s[e] >= '0' && s[e] <= '9')
                ++e;
            valLen = e - valPos;
            return valLen ? atoi(s.substr(valPos, valLen).c_str()) : -1;
        }
        pos = eol + 1;
    }
    return -1;
}

// want: 1 = on, 0 = off, -1 = toggle. Returns the new state (1/0) or -1 on failure.
int SetNr(int want)
{
    std::string s;
    size_t vp = 0, vl = 0;
    if (!ReadFileText(g_cfg, s))
    {
        logf(reshade::log::level::error, "AMS2 NR Hotkey: can't read %ls", g_cfg.c_str());
        return -1;
    }
    int stage = FindStage(s, vp, vl);
    if (stage < 0)
    {
        logf(reshade::log::level::error, "AMS2 NR Hotkey: no stage= line in %ls", g_cfg.c_str());
        return -1;
    }
    bool on = want < 0 ? stage == 0 : want == 1;
    int newStage = on ? g_onStage : 0;
    if (newStage != stage)
    {
        s.replace(vp, vl, std::to_string(newStage));
        // Write in place (the bridge only re-reads it); a temp + rename could race the bridge's open.
        HANDLE f = CreateFileW(g_cfg.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f == INVALID_HANDLE_VALUE)
        {
            logf(reshade::log::level::error, "AMS2 NR Hotkey: can't write %ls (error %lu)", g_cfg.c_str(), GetLastError());
            return -1;
        }
        DWORD w = 0;
        BOOL ok = WriteFile(f, s.data(), (DWORD)s.size(), &w, nullptr);
        CloseHandle(f);
        if (!ok || w != s.size())
        {
            logf(reshade::log::level::error, "AMS2 NR Hotkey: short write to %ls", g_cfg.c_str());
            return -1;
        }
    }
    logf(reshade::log::level::info, "AMS2 NR Hotkey: NR %s (stage=%d -> %d)", on ? "ON" : "OFF", stage, newStage);
    return on ? 1 : 0;
}

// Writes the AA settings for this NR state. 1 changed, 0 already right, -1 failed, -2 not managed.
int SyncAa(bool nrOn)
{
    auto get = [](const wchar_t *key, int def) { return (int)GetPrivateProfileIntW(L"antialiasing", key, def, g_ini.c_str()); };
    if (g_gfx.empty() || !get(L"Manage", 1))
        return -2;
    const aa::Values v = nrOn
        ? aa::Values{get(L"NrOn_SuperSampling", 0), get(L"NrOn_SmaaFxaa", 0), get(L"NrOn_Msaa", 0), get(L"NrOn_TemporalAA", 0)}
        : aa::Values{get(L"NrOff_SuperSampling", 3), get(L"NrOff_SmaaFxaa", 3), get(L"NrOff_Msaa", 0), get(L"NrOff_TemporalAA", 0)};
    return aa::Apply(g_gfx, v);
}

bool GameInFront(effect_runtime *rt)
{
    HWND fg = GetForegroundWindow();
    if (!fg)
        return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

void Switch(effect_runtime *rt, int want)
{
    int r = SetNr(want);
    int a = r < 0 ? -2 : SyncAa(r == 1);
    if (a != -2)
        logf(a < 0 ? reshade::log::level::error : reshade::log::level::info, "AMS2 NR Hotkey: AA settings for NR %s: %s",
             r ? "on" : "off", a < 0 ? "couldn't write graphicsconfigdx11.xml" : a ? "written, apply at next launch" : "already set");
    if (g_osdSeconds <= 0.0)
        return;
    HWND game = rt ? (HWND)rt->get_hwnd() : nullptr;
    if (!game)
        game = GetForegroundWindow();
    const bool restart = a >= 0 && (r == 1) != g_launchNr;
    osd::OsdShow(a == -1 ? (r == 1 ? L"NR: on (couldn't change AA settings)" : L"NR: off (couldn't change AA settings)") :
                 r == 1 ? (restart ? L"NR: on - restart to turn game AA off" : L"NR: on") :
                 r == 0 ? (restart ? L"NR: off - restart to turn game AA on" : L"NR: off") : L"NR: couldn't switch (see ReShade.log)", game,
                 (UINT)(g_osdSeconds * 1000.0));
}

void on_reshade_present(effect_runtime *rt)
{
    ReloadIniIfChanged();
    if (g_restoreOff)
    {
        g_restoreOff = false;
        SetNr(0);
    }
    bool t = HotkeyPressed(g_hkToggle, g_downToggle);
    bool on = HotkeyPressed(g_hkOn, g_downOn);
    bool off = HotkeyPressed(g_hkOff, g_downOff);
    if (!(t || on || off) || !GameInFront(rt))
        return;
    Switch(rt, on ? 1 : off ? 0 : -1);
}
} // namespace

BOOL APIENTRY DllMain(HMODULE mod, DWORD reason, LPVOID)
{
    switch (reason)
    {
    case DLL_PROCESS_ATTACH:
    {
        if (!reshade::register_addon(mod))
            return FALSE;
        wchar_t exe[MAX_PATH];
        GetModuleFileNameW(nullptr, exe, MAX_PATH);
        g_dir = exe;
        g_dir.erase(g_dir.find_last_of(L"\\/") + 1);
        g_ini = g_dir + L"ams2-nr-hotkey.ini";
        g_cfg = g_dir + L"dlss5-bridge.cfg";
        {
            std::string cfg;
            size_t vp = 0, vl = 0;
            g_gfx = aa::ConfigPath();
            const int stage = ReadFileText(g_cfg, cfg) ? FindStage(cfg, vp, vl) : -1;
            g_launchNr = stage > 0;
            if (stage == 0)
                g_restoreOff = SetNr(1) == 1;
        }
        reshade::register_event<reshade::addon_event::reshade_present>(on_reshade_present);
        break;
    }
    case DLL_PROCESS_DETACH:
        reshade::unregister_addon(mod);
        {
            // Again at exit, in case AMS2 saved its own settings after the last switch.
            std::string cfg;
            size_t vp = 0, vl = 0;
            const int stage = ReadFileText(g_cfg, cfg) ? FindStage(cfg, vp, vl) : -1;
            if (stage >= 0)
                SyncAa(stage > 0 && !g_restoreOff);
        }
        break;
    }
    return TRUE;
}
