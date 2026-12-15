#ifndef EMLAB_COMMON_H
#define EMLAB_COMMON_H

#ifndef WINVER
#define WINVER 0x0501
#endif
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0501
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x05010300
#endif
#ifndef _CRT_SECURE_NO_WARNINGS
#define _CRT_SECURE_NO_WARNINGS
#endif
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <string>
#include <vector>
#include <map>

#define EMLAB_AGENT_VERSION "1.0.0"
#define EMLAB_DEFAULT_PORT  18350

namespace emlab {

// RAII wrapper around Win32 CRITICAL_SECTION (100% XP SP3 native, zero ConcRT).
class CritSec {
public:
    CritSec() { InitializeCriticalSection(&cs_); }
    ~CritSec() { DeleteCriticalSection(&cs_); }
    void lock() { EnterCriticalSection(&cs_); }
    void unlock() { LeaveCriticalSection(&cs_); }
private:
    CRITICAL_SECTION cs_;
    CritSec(const CritSec&);
    CritSec& operator=(const CritSec&);
};

class ScopedLock {
public:
    explicit ScopedLock(CritSec& cs) : cs_(cs) { cs_.lock(); }
    ~ScopedLock() { cs_.unlock(); }
private:
    CritSec& cs_;
    ScopedLock(const ScopedLock&);
    ScopedLock& operator=(const ScopedLock&);
};

// High-resolution monotonic & UTC wall-clock helpers (XP SP3 compatible).
inline int64_t QpcNowTicks() {
    LARGE_INTEGER li;
    QueryPerformanceCounter(&li);
    return static_cast<int64_t>(li.QuadPart);
}

inline int64_t QpcFreq() {
    static int64_t s_freq = 0;
    if (s_freq == 0) {
        LARGE_INTEGER li;
        if (QueryPerformanceFrequency(&li) && li.QuadPart > 0) {
            s_freq = static_cast<int64_t>(li.QuadPart);
        } else {
            s_freq = 1000;
        }
    }
    return s_freq;
}

inline double QpcTicksToMs(int64_t delta_ticks) {
    return (static_cast<double>(delta_ticks) * 1000.0) / static_cast<double>(QpcFreq());
}

inline int64_t QpcTicksToUs(int64_t delta_ticks) {
    return static_cast<int64_t>((static_cast<double>(delta_ticks) * 1000000.0) / static_cast<double>(QpcFreq()));
}

inline std::string UtcNowIso8601() {
    SYSTEMTIME st;
    GetSystemTime(&st);
    char buf[64];
    _snprintf(buf, sizeof(buf), "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ",
              (unsigned)st.wYear, (unsigned)st.wMonth, (unsigned)st.wDay,
              (unsigned)st.wHour, (unsigned)st.wMinute, (unsigned)st.wSecond,
              (unsigned)st.wMilliseconds);
    buf[sizeof(buf) - 1] = '\0';
    return std::string(buf);
}

inline std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int needed = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), NULL, 0);
    if (needed <= 0) return std::wstring();
    std::wstring out((size_t)needed, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &out[0], needed);
    return out;
}

inline std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int needed = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), NULL, 0, NULL, NULL);
    if (needed <= 0) return std::string();
    std::string out((size_t)needed, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &out[0], needed, NULL, NULL);
    return out;
}

inline std::string TrimString(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) ++a;
    size_t b = s.size();
    while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) --b;
    return s.substr(a, b - a);
}

inline std::wstring GetExeDirectoryW() {
    wchar_t buf[MAX_PATH * 2];
    DWORD len = GetModuleFileNameW(NULL, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
    if (len == 0) return L".";
    std::wstring p(buf, len);
    size_t slash = p.find_last_of(L"\\/");
    if (slash == std::wstring::npos) return L".";
    return p.substr(0, slash);
}

} // namespace emlab

#endif // EMLAB_COMMON_H
