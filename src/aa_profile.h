// aa_profile.h - writes AMS2's anti-aliasing settings to match the NR state.
//
// AMS2 reads Documents\Automobilista 2\graphicsconfigdx11.xml when it starts, so a
// change here applies from the next launch. Only the four AA values are touched;
// every other byte of the file stays as the game wrote it.
#pragma once
#include <windows.h>
#include <string>

namespace aa
{
struct Values { int superSampling, smaaFxaa, msaa, temporal; };

// Replaces the number in  attr="N"  (attr must follow a space, so "supersampling"
// doesn't match "lowsupersampling"). False if it isn't there exactly once.
static bool SetAttr(std::string &s, const char *attr, int value)
{
    const std::string key = std::string(" ") + attr + "=\"";
    const size_t p = s.find(key);
    if (p == std::string::npos || s.find(key, p + 1) != std::string::npos)
        return false;
    const size_t v = p + key.size();
    size_t e = v;
    while (e < s.size() && s[e] >= '0' && s[e] <= '9')
        ++e;
    if (e == v || e >= s.size() || s[e] != '"')
        return false;
    s.replace(v, e - v, std::to_string(value));
    return true;
}

static std::wstring ConfigPath()
{
    // Registry rather than SHGetFolderPath: this runs while the DLL is loading.
    wchar_t buf[MAX_PATH];
    DWORD size = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\User Shell Folders",
                     L"Personal", RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
        return L"";
    return std::wstring(buf) + L"\\Automobilista 2\\graphicsconfigdx11.xml";
}

// 1 = changed, 0 = already right, -1 = failed (the file is left alone)
static int Apply(const std::wstring &path, const Values &v)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return -1;
    std::string s;
    LARGE_INTEGER sz;
    DWORD n = 0;
    bool ok = GetFileSizeEx(f, &sz) && sz.QuadPart > 0 && sz.QuadPart < (1 << 20);
    if (ok)
    {
        s.resize((size_t)sz.QuadPart);
        ok = ReadFile(f, &s[0], (DWORD)s.size(), &n, nullptr) && n == s.size();
    }
    CloseHandle(f);
    if (!ok || s.find("</Reflection>") == std::string::npos)
        return -1;
    const std::string before = s;
    if (!SetAttr(s, "supersampling", v.superSampling) || !SetAttr(s, "smaafxaa", v.smaaFxaa) ||
        !SetAttr(s, "antialias", v.msaa) || !SetAttr(s, "temporalantialiasenabled", v.temporal))
        return -1;
    if (s == before)
        return 0;
    // Temp file + swap, so a crash can't leave the game with half a settings file.
    const std::wstring tmp = path + L".nrtmp";
    f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return -1;
    ok = WriteFile(f, s.data(), (DWORD)s.size(), &n, nullptr) && n == s.size();
    CloseHandle(f);
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
    {
        DeleteFileW(tmp.c_str());
        return -1;
    }
    return 1;
}
} // namespace aa
