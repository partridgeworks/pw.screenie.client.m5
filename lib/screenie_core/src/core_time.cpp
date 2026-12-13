/**
 * core_time.cpp - Time rules that do not depend on hardware.
 */
#include "core_time.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace core {

static NowFn s_nowFn = nullptr;

void setNowFn(NowFn fn) {
    s_nowFn = fn;
}

time_t now() {
    return s_nowFn ? s_nowFn() : time(nullptr);
}

void applyTimezone(const char* posixTz) {
    setenv("TZ", posixTz, 1);
    tzset();
}

uint32_t dateKey(time_t t) {
    struct tm local;
    localtime_r(&t, &local);
    return (uint32_t)(local.tm_year + 1900) * 10000u
         + (uint32_t)(local.tm_mon + 1) * 100u
         + (uint32_t)local.tm_mday;
}

uint8_t weekday(time_t t) {
    struct tm local;
    localtime_r(&t, &local);
    return (uint8_t)local.tm_wday;
}

void formatDateKey(uint32_t key, char* buffer, size_t bufferSize) {
    snprintf(buffer, bufferSize, "%04u-%02u-%02u",
             (unsigned)(key / 10000u), (unsigned)((key / 100u) % 100u), (unsigned)(key % 100u));
}

bool isClockTrusted(time_t nowTime, time_t minValidTime, int64_t lastSyncTime, bool voltageLow) {
    if (voltageLow) return false;
    if (nowTime < minValidTime) return false;
    if (lastSyncTime <= 0) return false;
    // Allow a minute of slack for the gap between a sync and the save of its timestamp.
    if ((int64_t)nowTime < lastSyncTime - 60) return false;
    return true;
}

bool isClockSyncDue(time_t nowTime, int64_t lastSyncTime, uint32_t intervalSeconds, bool trusted) {
    if (!trusted) return true;
    int64_t elapsed = (int64_t)nowTime - lastSyncTime;
    return elapsed < 0 || elapsed >= (int64_t)intervalSeconds;
}

int64_t utcToEpoch(int year, int month, int day, int hour, int minute, int second) {
    // Days from civil date (proleptic Gregorian), then seconds.
    int y = year - (month <= 2 ? 1 : 0);
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned doy = (153u * (unsigned)(month + (month > 2 ? -3 : 9)) + 2u) / 5u + (unsigned)day - 1u;
    unsigned doe = yoe * 365u + yoe / 4u - yoe / 100u + doy;
    int64_t days = (int64_t)era * 146097 + (int64_t)doe - 719468;
    return days * 86400 + (int64_t)hour * 3600 + (int64_t)minute * 60 + second;
}

time_t parseHttpDate(const char* text) {
    if (text == nullptr) return 0;

    // Expected: "Sun, 13 Dec 2026 10:00:00 GMT". Skip the day name.
    const char* comma = strchr(text, ',');
    const char* p = comma ? comma + 1 : text;

    int day = 0, year = 0, hour = 0, minute = 0, second = 0;
    char monthName[4] = {0};
    if (sscanf(p, " %d %3s %d %d:%d:%d", &day, monthName, &year, &hour, &minute, &second) != 6) {
        return 0;
    }

    static const char* const MONTHS = "JanFebMarAprMayJunJulAugSepOctNovDec";
    const char* found = strstr(MONTHS, monthName);
    if (found == nullptr || ((found - MONTHS) % 3) != 0) return 0;
    int month = (int)((found - MONTHS) / 3) + 1;

    if (year < 2000 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60) return 0;

    return (time_t)utcToEpoch(year, month, day, hour, minute, second);
}

} // namespace core
