/**
 * clock_service.cpp - The only owner of the clock.
 */
#include "clock_service.h"

#include <Arduino.h>
#include <M5Unified.h>
#include <sys/time.h>

#include "config.h"
#include "core_time.h"
#include "persistence.h"

ClockService::ClockService()
    : _trusted(false)
    , _syncRequested(false)
    , _lastSync(0)
{
}

void ClockService::begin() {
    // M5.begin() has already copied the clock chip (UTC) into the system
    // clock. Local dates use the configured timezone from here on.
    core::applyTimezone(APP_TIMEZONE);

    _lastSync = PersistenceManager::getInstance().getLastNtpSyncTime();

    // The chip raises its voltage-low flag when it has lost power, which is
    // what happens when the battery drains completely.
    bool voltageLow = M5.Rtc.isEnabled() ? M5.Rtc.getVoltLow() : true;
    time_t current = time(nullptr);

    _trusted = core::isClockTrusted(current, (time_t)CLOCK_MIN_VALID_EPOCH, _lastSync, voltageLow);

    Serial.printf("[Clock] now=%ld lastSync=%lld voltageLow=%d -> %s\n",
                  (long)current, (long long)_lastSync, voltageLow,
                  _trusted ? "trusted" : "NOT trusted");
}

bool ClockService::isSyncDue() const {
    if (_syncRequested) return true;
    return core::isClockSyncDue(time(nullptr), _lastSync,
                                (uint32_t)NTP_SYNC_INTERVAL_HOURS * 3600u, _trusted);
}

void ClockService::applyNetworkTime(time_t utcEpoch, bool setSystemClock) {
    if (utcEpoch < (time_t)CLOCK_MIN_VALID_EPOCH) {
        Serial.printf("[Clock] Ignoring implausible network time %ld\n", (long)utcEpoch);
        return;
    }

    if (setSystemClock) {
        struct timeval tv;
        tv.tv_sec = utcEpoch;
        tv.tv_usec = 0;
        settimeofday(&tv, nullptr);
    }

    // The clock chip is kept in UTC. Writing it also clears its voltage-low flag.
    if (M5.Rtc.isEnabled()) {
        time_t current = time(nullptr);
        struct tm utc;
        gmtime_r(&current, &utc);
        M5.Rtc.setDateTime(&utc);
    }

    _lastSync = (int64_t)time(nullptr);
    PersistenceManager::getInstance().saveLastNtpSyncTime(_lastSync);

    if (!_trusted) {
        Serial.println("[Clock] Clock is now trusted");
    }
    _trusted = true;
    _syncRequested = false;
}

void ClockService::requestSync() {
    _syncRequested = true;
}

time_t ClockService::now() const {
    return time(nullptr);
}

uint32_t ClockService::todayKey() const {
    return core::dateKey(time(nullptr));
}

void ClockService::todayString(char* buffer, size_t bufferSize) const {
    core::formatDateKey(todayKey(), buffer, bufferSize);
}
