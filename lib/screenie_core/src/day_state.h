/**
 * day_state.h - The single record of "today" and the rules for changing it.
 *
 * DayRecord is the one persisted description of the current day: which date
 * it is, the allowance, the time consumed, any running session and any
 * pending request for more time. DayManager applies that record to the
 * ScreenTimer and is the only place that decides when a new day starts.
 *
 * Nothing here touches hardware, so it is covered by host unit tests.
 */
#ifndef DAY_STATE_H
#define DAY_STATE_H

#include <stdint.h>
#include <time.h>
#include "screen_timer.h"

constexpr uint32_t DAY_RECORD_MAGIC = 0x53444159;  // "SDAY"
constexpr uint16_t DAY_RECORD_VERSION = 2;

/** Marker values in DayRecord::weekMinutes. */
constexpr int16_t WEEK_MINUTES_UNKNOWN = -1;
constexpr int16_t WEEK_MINUTES_UNLIMITED = -2;

/** Timer allowance used to represent "unlimited" (large, but safe from overflow). */
constexpr uint32_t UNLIMITED_ALLOWANCE_SECONDS = UINT32_MAX / 2;

/**
 * DayRecord - Persisted as one blob. Plain data only.
 * Bump DAY_RECORD_VERSION when the layout changes.
 */
struct DayRecord {
    uint32_t magic;
    uint16_t version;
    uint16_t size;

    uint32_t dateKey;             // Local date YYYYMMDD this record describes, 0 = none yet
    uint32_t allowanceSeconds;    // Today's allowance (meaningful when allowanceKnown)
    uint32_t consumedSeconds;     // Time used in completed sessions today
    int64_t  sessionStart;        // UTC epoch when the running session started, 0 = not running
    int64_t  allowanceFetchedAt;  // UTC epoch of the last server fetch for dateKey, 0 = never

    uint8_t  allowanceKnown;      // 1 when allowanceSeconds or unlimited is usable
    uint8_t  unlimited;           // 1 when today has no limit
    uint8_t  allowanceFromServer; // 1 when today's allowance came from the server, 0 = cached schedule
    uint8_t  reserved;

    // Start time of the session the server has already been told is in
    // progress. Compared with the running session's start, so it needs no
    // clearing when a session ends.
    int64_t  announcedSessionStart;

    int16_t  weekMinutes[7];      // Cached base schedule, index 0 = Sunday
    uint16_t reserved2;

    char     pendingGrantId[32];  // Server id of an unanswered "more time" request
    int64_t  pendingGrantAt;      // UTC epoch when that request was made
};

/** A session that ended without the user stopping it, to be reported to the server. */
struct ClosedSession {
    bool     valid;
    int64_t  start;
    uint32_t durationSeconds;
};

struct ReconcileResult {
    bool dayChanged;          // A new day started
    bool expiredWhileAway;    // A session ran out of allowance while the device was asleep or off
    ClosedSession closed;     // Session ended by the day change or by expiry
};

class DayManager {
public:
    explicit DayManager(ScreenTimer& timer);

    /** Reset to an empty record (first run, logout, different child). */
    void reset();

    /**
     * Load a persisted record. Rejects records with the wrong magic, version
     * or size. A running session is held back until reconcile() confirms the
     * date, so it is never evaluated against an untrusted clock.
     * @return false if the record was rejected and an empty one is used instead
     */
    bool load(const DayRecord& record);

    /**
     * Bring the record in line with the current date. Call only when the
     * clock is trusted: at boot, after a time sync, and periodically.
     */
    ReconcileResult reconcile(time_t now);

    /**
     * Apply today's allowance from the server.
     * @return a session to report if the new allowance ended a running one
     */
    ClosedSession applyServerAllowance(uint32_t minutes, bool unlimited, time_t now);

    /** Store the weekly base schedule for offline use (index 0 = Sunday). */
    void applyWeekSchedule(const int16_t minutes[7]);

    /** Zero the time consumed today (parent action). */
    void resetConsumed();

    /**
     * Should the server be told that a session is in progress? True once the
     * running session is older than minElapsedSeconds (so it can no longer be
     * cancelled as a mistake) and has not been announced yet.
     */
    bool sessionNeedsAnnouncing(time_t now, uint32_t minElapsedSeconds) const;

    /** Record that the server knows about the session that started at sessionStart. */
    void markSessionAnnounced(int64_t sessionStart);

    void setPendingGrant(const char* grantId, time_t now);
    void clearPendingGrant();
    bool hasPendingGrant() const;

    /** Current record, refreshed from the timer. */
    const DayRecord& record();

    bool allowanceKnown() const { return _record.allowanceKnown != 0; }
    bool unlimited() const { return _record.unlimited != 0; }
    /** True when the allowance in use did not come from the server today. */
    bool allowanceStale() const { return allowanceKnown() && _record.allowanceFromServer == 0; }
    bool weekScheduleComplete() const;
    uint32_t dateKey() const { return _record.dateKey; }
    int64_t allowanceFetchedAt() const { return _record.allowanceFetchedAt; }
    const char* pendingGrantId() const { return _record.pendingGrantId; }
    int64_t pendingGrantAt() const { return _record.pendingGrantAt; }

    /** True when something changed that should be saved. */
    bool isDirty() const { return _dirty; }
    void markDirty() { _dirty = true; }
    void clearDirty() { _dirty = false; }

private:
    ScreenTimer& _timer;
    DayRecord _record;
    int64_t _heldSessionStart;  // Session from the loaded record, not yet resumed
    bool _dirty;

    void applyAllowanceToTimer();
};

#endif // DAY_STATE_H
