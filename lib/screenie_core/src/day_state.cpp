/**
 * day_state.cpp - The single record of "today" and the rules for changing it.
 */
#include "day_state.h"

#include <string.h>
#include "core_log.h"
#include "core_time.h"

DayManager::DayManager(ScreenTimer& timer)
    : _timer(timer)
    , _heldSessionStart(0)
    , _dirty(false)
{
    reset();
    _dirty = false;
}

void DayManager::reset() {
    memset(&_record, 0, sizeof(_record));
    _record.magic = DAY_RECORD_MAGIC;
    _record.version = DAY_RECORD_VERSION;
    _record.size = (uint16_t)sizeof(DayRecord);
    for (int i = 0; i < 7; i++) {
        _record.weekMinutes[i] = WEEK_MINUTES_UNKNOWN;
    }
    _heldSessionStart = 0;
    _timer.begin(0, 0);
    _dirty = true;
}

bool DayManager::load(const DayRecord& record) {
    if (record.magic != DAY_RECORD_MAGIC ||
        record.version != DAY_RECORD_VERSION ||
        record.size != sizeof(DayRecord)) {
        CORE_LOG("[Day] Stored record rejected (magic/version/size) - starting empty\n");
        reset();
        return false;
    }

    _record = record;
    _record.pendingGrantId[sizeof(_record.pendingGrantId) - 1] = '\0';
    _heldSessionStart = _record.sessionStart;

    // Restore allowance and completed time. The running session, if any, is
    // resumed by reconcile() once the date is known to be right.
    _timer.begin(0, 0);
    applyAllowanceToTimer();
    _timer.setConsumedTodaySeconds(_record.consumedSeconds);

    _dirty = false;
    CORE_LOG("[Day] Loaded record: date=%lu allowance=%lu consumed=%lu session=%lld known=%d fromServer=%d\n",
             (unsigned long)_record.dateKey, (unsigned long)_record.allowanceSeconds,
             (unsigned long)_record.consumedSeconds, (long long)_record.sessionStart,
             _record.allowanceKnown, _record.allowanceFromServer);
    return true;
}

void DayManager::applyAllowanceToTimer() {
    if (!_record.allowanceKnown) {
        _timer.setAllowance(0);
    } else if (_record.unlimited) {
        _timer.setAllowance(UNLIMITED_ALLOWANCE_SECONDS);
    } else {
        _timer.setAllowance(_record.allowanceSeconds);
    }
}

ReconcileResult DayManager::reconcile(time_t now) {
    ReconcileResult result;
    result.dayChanged = false;
    result.expiredWhileAway = false;
    result.closed.valid = false;
    result.closed.start = 0;
    result.closed.durationSeconds = 0;

    uint32_t today = core::dateKey(now);

    if (_record.dateKey != today) {
        // ---- A new day ----
        int64_t sessionStart = _heldSessionStart;
        if (_timer.isRunning()) {
            sessionStart = (int64_t)_timer.getSessionStartTime();
        }

        if (sessionStart > 0 && _record.dateKey != 0) {
            // A session was still running when the day ended. Report it,
            // capped at what was left of the old day's allowance.
            uint32_t completed = _timer.getCompletedSessionsSeconds();
            uint32_t oldAllowance = _timer.getTotalAllowance();
            uint32_t oldRemaining = (oldAllowance > completed) ? (oldAllowance - completed) : 0;
            int64_t elapsed = (int64_t)now - sessionStart;
            if (elapsed < 0) elapsed = 0;
            uint32_t duration = (elapsed > (int64_t)oldRemaining) ? oldRemaining : (uint32_t)elapsed;
            if (duration > 0) {
                result.closed.valid = true;
                result.closed.start = sessionStart;
                result.closed.durationSeconds = duration;
            }
        }
        if (_timer.isRunning()) {
            _timer.abortSession();
        }
        _heldSessionStart = 0;

        CORE_LOG("[Day] New day: %lu -> %lu\n", (unsigned long)_record.dateKey, (unsigned long)today);

        _record.dateKey = today;
        _record.consumedSeconds = 0;
        _record.sessionStart = 0;
        _record.allowanceFetchedAt = 0;
        _record.allowanceFromServer = 0;
        _record.pendingGrantId[0] = '\0';
        _record.pendingGrantAt = 0;

        // Until the server answers, fall back to the cached base schedule.
        int16_t cached = _record.weekMinutes[core::weekday(now) % 7];
        if (cached == WEEK_MINUTES_UNLIMITED) {
            _record.allowanceKnown = 1;
            _record.unlimited = 1;
            _record.allowanceSeconds = 0;
        } else if (cached >= 0) {
            _record.allowanceKnown = 1;
            _record.unlimited = 0;
            _record.allowanceSeconds = (uint32_t)cached * 60u;
        } else {
            _record.allowanceKnown = 0;
            _record.unlimited = 0;
            _record.allowanceSeconds = 0;
        }

        _timer.begin(0, 0);
        applyAllowanceToTimer();

        result.dayChanged = true;
        _dirty = true;
        return result;
    }

    // ---- Same day ----
    if (_heldSessionStart > 0) {
        int64_t start = _heldSessionStart;
        _heldSessionStart = 0;

        uint32_t remainingBefore = _timer.calculateRemainingSeconds();
        if (_timer.startFromTimestamp((time_t)start)) {
            CORE_LOG("[Day] Resumed running session from %lld\n", (long long)start);
        } else {
            // The allowance ran out while the device was asleep or off.
            result.expiredWhileAway = true;
            if (remainingBefore > 0) {
                result.closed.valid = true;
                result.closed.start = start;
                result.closed.durationSeconds = remainingBefore;
            }
            _dirty = true;
        }
    }

    return result;
}

ClosedSession DayManager::applyServerAllowance(uint32_t minutes, bool unlimited, time_t now) {
    ClosedSession closed;
    closed.valid = false;
    closed.start = 0;
    closed.durationSeconds = 0;

    // If the new allowance is already used up, a running session ends here.
    bool wasRunning = _timer.isRunning();
    int64_t start = (int64_t)_timer.getSessionStartTime();
    uint32_t sessionSeconds = _timer.getCurrentSessionSeconds();

    _record.allowanceKnown = 1;
    _record.unlimited = unlimited ? 1 : 0;
    _record.allowanceSeconds = unlimited ? 0 : minutes * 60u;
    _record.allowanceFromServer = 1;
    _record.allowanceFetchedAt = (int64_t)now;
    applyAllowanceToTimer();

    if (wasRunning && !_timer.isRunning() && sessionSeconds > 0) {
        closed.valid = true;
        closed.start = start;
        closed.durationSeconds = sessionSeconds;
    }

    _dirty = true;
    return closed;
}

void DayManager::applyWeekSchedule(const int16_t minutes[7]) {
    if (memcmp(_record.weekMinutes, minutes, sizeof(_record.weekMinutes)) != 0) {
        memcpy(_record.weekMinutes, minutes, sizeof(_record.weekMinutes));
        _dirty = true;
    }
}

bool DayManager::weekScheduleComplete() const {
    for (int i = 0; i < 7; i++) {
        if (_record.weekMinutes[i] == WEEK_MINUTES_UNKNOWN) return false;
    }
    return true;
}

void DayManager::resetConsumed() {
    if (_timer.isRunning()) {
        _timer.abortSession();
    }
    _heldSessionStart = 0;
    _timer.setConsumedTodaySeconds(0);
    _dirty = true;
}

bool DayManager::sessionNeedsAnnouncing(time_t now, uint32_t minElapsedSeconds) const {
    if (!_timer.isRunning()) {
        return false;
    }
    int64_t start = (int64_t)_timer.getSessionStartTime();
    if (start <= 0 || start == _record.announcedSessionStart) {
        return false;
    }
    return ((int64_t)now - start) >= (int64_t)minElapsedSeconds;
}

void DayManager::markSessionAnnounced(int64_t sessionStart) {
    if (_record.announcedSessionStart != sessionStart) {
        _record.announcedSessionStart = sessionStart;
        _dirty = true;
    }
}

void DayManager::setPendingGrant(const char* grantId, time_t now) {
    strncpy(_record.pendingGrantId, grantId, sizeof(_record.pendingGrantId) - 1);
    _record.pendingGrantId[sizeof(_record.pendingGrantId) - 1] = '\0';
    _record.pendingGrantAt = (int64_t)now;
    _dirty = true;
}

void DayManager::clearPendingGrant() {
    if (_record.pendingGrantId[0] != '\0') {
        _record.pendingGrantId[0] = '\0';
        _record.pendingGrantAt = 0;
        _dirty = true;
    }
}

bool DayManager::hasPendingGrant() const {
    return _record.pendingGrantId[0] != '\0';
}

const DayRecord& DayManager::record() {
    _record.consumedSeconds = _timer.getCompletedSessionsSeconds();
    if (_timer.isRunning()) {
        _record.sessionStart = (int64_t)_timer.getSessionStartTime();
    } else {
        _record.sessionStart = _heldSessionStart;
    }
    return _record;
}
