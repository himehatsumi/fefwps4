// Win32 shim: clocks. QueryPerformanceCounter is CLOCK_MONOTONIC in nanoseconds (frequency 1 GHz; the id reaches libkernel as FreeBSD's
// 4 through clock_ids.cpp); wall-clock times are FILETIMEs
// (100 ns since 1601) built from CLOCK_REALTIME; the time zone is UTC (the PS4 setting is read in Phase 3 where it matters).
#include <time.h>

#include "internal.h"

namespace {
constexpr int64_t kUnixToFiletime = 116444736000000000ll;
void realtime_ft(LPFILETIME ft) {
    timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    const uint64_t t = (uint64_t)ts.tv_sec * 10000000ull + (uint64_t)ts.tv_nsec / 100 + (uint64_t)kUnixToFiletime;
    ft->dwLowDateTime = (DWORD)t;
    ft->dwHighDateTime = (DWORD)(t >> 32);
}
void tm_to_st(const tm& t, int ms, LPSYSTEMTIME st) {
    st->wYear = (WORD)(t.tm_year + 1900);
    st->wMonth = (WORD)(t.tm_mon + 1);
    st->wDayOfWeek = (WORD)t.tm_wday;
    st->wDay = (WORD)t.tm_mday;
    st->wHour = (WORD)t.tm_hour;
    st->wMinute = (WORD)t.tm_min;
    st->wSecond = (WORD)t.tm_sec;
    st->wMilliseconds = (WORD)ms;
}
}  // namespace

extern "C" {

BOOL QueryPerformanceCounter(LARGE_INTEGER* c) {
    c->QuadPart = (LONGLONG)nxw::now_ns();
    return TRUE;
}
BOOL QueryPerformanceFrequency(LARGE_INTEGER* f) {
    f->QuadPart = 1000000000ll;
    return TRUE;
}
ULONGLONG GetTickCount64(void) { return nxw::now_ns() / 1000000ull; }
DWORD GetTickCount(void) { return (DWORD)GetTickCount64(); }

void GetSystemTimeAsFileTime(LPFILETIME ft) { realtime_ft(ft); }
void GetSystemTimePreciseAsFileTime(LPFILETIME ft) { realtime_ft(ft); }
void GetSystemTime(LPSYSTEMTIME st) {
    timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    tm t;
    gmtime_r(&ts.tv_sec, &t);
    tm_to_st(t, (int)(ts.tv_nsec / 1000000), st);
}
void GetLocalTime(LPSYSTEMTIME st) { GetSystemTime(st); }      // UTC: the time zone is UTC here
BOOL FileTimeToSystemTime(const FILETIME* ft, LPSYSTEMTIME st) {
    const uint64_t t = ((uint64_t)ft->dwHighDateTime << 32) | ft->dwLowDateTime;
    if (t < (uint64_t)kUnixToFiletime) { SetLastError(ERROR_INVALID_PARAMETER); return FALSE; }
    const uint64_t u = t - (uint64_t)kUnixToFiletime;
    const time_t secs = (time_t)(u / 10000000ull);
    tm tmv;
    gmtime_r(&secs, &tmv);
    tm_to_st(tmv, (int)((u / 10000ull) % 1000), st);
    return TRUE;
}
BOOL SystemTimeToFileTime(const SYSTEMTIME* st, LPFILETIME ft) {
    tm t{};
    t.tm_year = st->wYear - 1900;
    t.tm_mon = st->wMonth - 1;
    t.tm_mday = st->wDay;
    t.tm_hour = st->wHour;
    t.tm_min = st->wMinute;
    t.tm_sec = st->wSecond;
    const time_t secs = timegm(&t);
    const uint64_t v = ((uint64_t)secs * 1000ull + st->wMilliseconds) * 10000ull + (uint64_t)kUnixToFiletime;
    ft->dwLowDateTime = (DWORD)v;
    ft->dwHighDateTime = (DWORD)(v >> 32);
    return TRUE;
}

static void utc_zone(PTIME_ZONE_INFORMATION tz) {
    memset(tz, 0, sizeof *tz);
    wcscpy(tz->StandardName, L"UTC");
    wcscpy(tz->DaylightName, L"UTC");
}
DWORD GetTimeZoneInformation(PTIME_ZONE_INFORMATION tz) {
    utc_zone(tz);
    return 0;    // TIME_ZONE_ID_UNKNOWN
}
DWORD GetDynamicTimeZoneInformation(PDYNAMIC_TIME_ZONE_INFORMATION d) {
    memset(d, 0, sizeof *d);
    wcscpy(d->StandardName, L"UTC");
    wcscpy(d->DaylightName, L"UTC");
    wcscpy(d->TimeZoneKeyName, L"UTC");
    return 0;
}
BOOL GetTimeZoneInformationForYear(USHORT, PDYNAMIC_TIME_ZONE_INFORMATION, PTIME_ZONE_INFORMATION tz) {
    utc_zone(tz);
    return TRUE;
}
BOOL GetSystemTimes(LPFILETIME idle, LPFILETIME kernel, LPFILETIME user) {
    // no per-system CPU accounting on the PS4 userland: zeros (the gauges show 0 %)
    if (idle) memset(idle, 0, sizeof *idle);
    if (kernel) memset(kernel, 0, sizeof *kernel);
    if (user) memset(user, 0, sizeof *user);
    return TRUE;
}

}  // extern "C"
