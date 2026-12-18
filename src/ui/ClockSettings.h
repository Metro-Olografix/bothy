#pragma once
#include <cstdint>
#include <ctime>
#include <string>

namespace bothy::clock {
// Existing UserConfig timezone indices. No radio-region change is implied.
struct Zone { uint8_t index; const char* name; const char* posix; };
inline constexpr Zone zones[] = {
    {10, "Rome / Central Europe", "CET-1CEST,M3.5.0,M10.5.0/3"},
    {9, "London", "GMT0BST,M3.5.0/1,M10.5.0"},
    {6, "New York", "EST5EDT,M3.2.0,M11.1.0"},
    {2, "Los Angeles", "PST8PDT,M3.2.0,M11.1.0"},
    {17, "Singapore", "<+08>-8"},
    {18, "Tokyo", "JST-9"},
    {19, "Sydney", "AEST-10AEDT,M10.1.0,M4.1.0/3"}
};
inline const Zone* zone(uint8_t index) {
    for (const auto& z : zones) if (z.index == index) return &z;
    return nullptr;
}

// Accept only an exact local YYYY-MM-DD HH:MM; round-trip rejects invalid calendar dates and
// skipped DST times. Repeated DST times are ambiguous, so require a different minute.
inline bool parseLocal(const std::string& value, int64_t& epoch) {
    if (value.size() != 16 || value[4] != '-' || value[7] != '-' || value[10] != ' ' || value[13] != ':') return false;
    for (size_t i = 0; i < value.size(); ++i)
        if (i != 4 && i != 7 && i != 10 && i != 13 && (value[i] < '0' || value[i] > '9')) return false;
    auto n = [&](size_t i, size_t count) { int r=0; while(count--) r=r*10+value[i++]-'0'; return r; };
    const int year=n(0,4), month=n(5,2), day=n(8,2), hour=n(11,2), minute=n(14,2);
    if (year < 2024 || year > 2037 || month<1 || month>12 || day<1 || day>31 || hour>23 || minute>59) return false;
    time_t candidates[2]{};
    unsigned found=0;
    for (int dst=0; dst<=1; ++dst) {
        tm t{}; t.tm_year=year-1900; t.tm_mon=month-1; t.tm_mday=day; t.tm_hour=hour; t.tm_min=minute; t.tm_isdst=dst;
        time_t e=std::mktime(&t);
        tm r{};
        if (e<1700000000 || !localtime_r(&e,&r) || r.tm_year!=year-1900 || r.tm_mon!=month-1 ||
            r.tm_mday!=day || r.tm_hour!=hour || r.tm_min!=minute) continue;
        if (!found || e!=candidates[0]) candidates[found++]=e;
    }
    if (found!=1) return false;
    epoch=static_cast<int64_t>(candidates[0]); return true;
}
inline std::string formatLocal(int64_t epoch) {
    if (epoch<=0) return {};
    time_t t=static_cast<time_t>(epoch); tm r{};
    char b[20]{}; if (!localtime_r(&t,&r)) return {};
    return std::strftime(b,sizeof b,"%Y-%m-%d %H:%M",&r) ? b : "";
}
} // namespace bothy::clock
