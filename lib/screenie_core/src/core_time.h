/**
 * core_time.h - Time rules that do not depend on hardware.
 *
 * All code that needs "now", "today" or "is the clock right?" goes through
 * here (on the device, via ClockService). Unit tests replace the time source.
 */
#ifndef CORE_TIME_H
#define CORE_TIME_H

#include <stdint.h>
#include <stddef.h>
#include <time.h>

namespace core {

/** POSIX timezone rule for the UK (GMT in winter, BST in summer). */
constexpr const char* TZ_EUROPE_LONDON = "GMT0BST,M3.5.0/1,M10.5.0";

using NowFn = time_t (*)();

/** Replace the time source (unit tests). Pass nullptr to restore the system clock. */
void setNowFn(NowFn fn);

/** Current time as UTC epoch seconds. */
time_t now();

/** Set the process timezone used for local dates. */
void applyTimezone(const char* posixTz);

/** Local calendar date as YYYYMMDD (for example 20261213). */
uint32_t dateKey(time_t t);

/** Local day of week, 0 = Sunday. */
uint8_t weekday(time_t t);

/** Format a date key as "YYYY-MM-DD". */
void formatDateKey(uint32_t key, char* buffer, size_t bufferSize);

/**
 * Can the clock be believed?
 *
 * It cannot if the clock chip reports it lost power, if the time is before
 * the earliest date this firmware could be running, if no network sync has
 * ever been recorded, or if the time is earlier than the last recorded sync.
 */
bool isClockTrusted(time_t nowTime, time_t minValidTime, int64_t lastSyncTime, bool voltageLow);

/** Should a network time sync be attempted? Always true for an untrusted clock. */
bool isClockSyncDue(time_t nowTime, int64_t lastSyncTime, uint32_t intervalSeconds, bool trusted);

/**
 * Parse an HTTP Date header ("Sun, 13 Dec 2026 10:00:00 GMT").
 * @return UTC epoch seconds, or 0 if the text cannot be parsed
 */
time_t parseHttpDate(const char* text);

/** Convert broken-down UTC time to epoch seconds, independent of timezone. */
int64_t utcToEpoch(int year, int month, int day, int hour, int minute, int second);

} // namespace core

#endif // CORE_TIME_H
