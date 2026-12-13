/**
 * clock_service.h - The only owner of the clock.
 *
 * Reads the hardware clock chip, decides whether the time can be trusted,
 * and applies time received from the network. Everything else asks this
 * class for the time and the date. Main loop only.
 */
#ifndef CLOCK_SERVICE_H
#define CLOCK_SERVICE_H

#include <stdint.h>
#include <stddef.h>
#include <time.h>

class ClockService {
public:
    ClockService();

    /** Call once after M5.begin() and after persistence is ready. */
    void begin();

    /** Can the current time and date be believed? */
    bool isTrusted() const { return _trusted; }

    /** Is a network time sync wanted (untrusted clock, or routine interval reached)? */
    bool isSyncDue() const;

    /**
     * Accept a time received from the network (NTP or the server's Date
     * header). Sets the system clock and the clock chip, records the sync,
     * and marks the clock as trusted.
     * @param setSystemClock false when the system clock was already set (NTP)
     */
    void applyNetworkTime(time_t utcEpoch, bool setSystemClock);

    /** Ask for a sync at the next opportunity, whatever the routine interval says. */
    void requestSync();

    time_t now() const;

    /** Local date as YYYYMMDD. Only meaningful when trusted. */
    uint32_t todayKey() const;

    /** Local date as "YYYY-MM-DD". Only meaningful when trusted. */
    void todayString(char* buffer, size_t bufferSize) const;

private:
    bool _trusted;
    bool _syncRequested;
    int64_t _lastSync;
};

#endif // CLOCK_SERVICE_H
