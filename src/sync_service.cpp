/**
 * sync_service.cpp - Decides what network work to do next, and applies the results.
 */
#include "sync_service.h"

#include <Arduino.h>
#include <string.h>

#include "app.h"
#include "app_state.h"
#include "clock_service.h"
#include "config.h"
#include "day_state.h"
#include "outbox.h"

static void copyText(char* destination, size_t size, const char* source) {
    strncpy(destination, source ? source : "", size - 1);
    destination[size - 1] = '\0';
}

SyncService::SyncService(ClockService& clock, DayManager& day, Outbox& outbox)
    : _clock(clock)
    , _day(day)
    , _outbox(outbox)
    , _listener(nullptr)
    , _seq(0)
    , _wantAllowance(false)
    , _wantSchedule(false)
    , _refreshPending(false)
    , _clockGaveUp(false)
    , _authFailed(false)
    , _outboxDirty(false)
    , _announceInFlight(0)
    , _grantRequestWanted(false)
    , _grantLastPollMs(0)
    , _grantPolledThisWake(false)
    , _pairInitWanted(false)
    , _pairStartMs(0)
    , _pairLastPollMs(0)
    , _familyWanted(false)
{
    _pairCode[0] = '\0';
    memset(&_request, 0, sizeof(_request));
    memset(&_result, 0, sizeof(_result));
}

bool SyncService::begin(SyncListener* listener) {
    _listener = listener;
    return _worker.begin();
}

// ============================================================================
// User-initiated work
// ============================================================================

void SyncService::userRefresh() {
    _backoff.reset();
    _clockGaveUp = false;
    _authFailed = false;
    _refreshPending = true;
    _clock.requestSync();
    _wantAllowance = true;
    _wantSchedule = true;
}

void SyncService::requestMoreTime() {
    _backoff.reset();
    _grantRequestWanted = true;
}

void SyncService::startPairing() {
    _backoff.reset();
    _pairCode[0] = '\0';
    _pairInitWanted = true;
}

void SyncService::stopPairing() {
    _pairInitWanted = false;
    _pairCode[0] = '\0';
}

void SyncService::requestFamily() {
    _backoff.reset();
    _familyWanted = true;
}

bool SyncService::isGrantPollActive() const {
    if (!_day.hasPendingGrant() || !_clock.isTrusted()) {
        return false;
    }
    int64_t age = (int64_t)_clock.now() - _day.pendingGrantAt();
    return age >= 0 && age < (int64_t)GRANT_ACTIVE_POLL_SECS;
}

bool SyncService::takeOutboxDirty() {
    bool dirty = _outboxDirty;
    _outboxDirty = false;
    return dirty;
}

// ============================================================================
// Scheduling
// ============================================================================

void SyncService::tick(uint32_t nowMs) {
    if (_worker.poll(_result)) {
        handle(nowMs);
    }
    if (_worker.isBusy()) {
        return;
    }
    if (pickNext(nowMs)) {
        if (!_worker.submit(_request)) {
            Serial.println("[Sync] Could not submit request");
        }
    }
}

void SyncService::prepare(NetJob job) {
    const UserSession& session = AppState::getInstance().getSession();

    memset(&_request, 0, sizeof(_request));
    _request.job = job;
    _request.seq = ++_seq;
    copyText(_request.apiKey, sizeof(_request.apiKey), session.apiKey);
    copyText(_request.familyId, sizeof(_request.familyId), session.familyId);
    copyText(_request.childId, sizeof(_request.childId), session.selectedChildId);
    copyText(_request.childName, sizeof(_request.childName), session.selectedChildName);
    if (_clock.isTrusted()) {
        _clock.todayString(_request.date, sizeof(_request.date));
    }
}

bool SyncService::pickNext(uint32_t nowMs) {
    AppState& appState = AppState::getInstance();
    const UserSession& session = appState.getSession();
    bool loggedIn = appState.isLoggedIn();
    bool haveChild = loggedIn && appState.hasSelectedChild() && session.familyId[0] != '\0';

    // ---- Work the user is waiting for ----

    if (_pairInitWanted) {
        _pairInitWanted = false;
        prepare(NetJob::PAIR_INIT);
        return true;
    }

    if (_pairCode[0] != '\0') {
        if (nowMs - _pairStartMs >= LOGIN_POLL_TIMEOUT_MS) {
            Serial.println("[Sync] Pairing timed out");
            _pairCode[0] = '\0';
            memset(&_result, 0, sizeof(_result));
            emit(SyncEvent::PAIR_EXPIRED);
        } else if (nowMs - _pairLastPollMs >= LOGIN_POLL_INTERVAL_MS) {
            _pairLastPollMs = nowMs;
            prepare(NetJob::PAIR_POLL);
            copyText(_request.id, sizeof(_request.id), _pairCode);
            return true;
        }
    }

    if (_familyWanted) {
        _familyWanted = false;
        if (loggedIn) {
            prepare(NetJob::FETCH_FAMILY);
            return true;
        }
        memset(&_result, 0, sizeof(_result));
        emit(SyncEvent::FAMILY_FAILED);
    }

    if (_grantRequestWanted) {
        _grantRequestWanted = false;
        if (haveChild && _clock.isTrusted()) {
            prepare(NetJob::REQUEST_GRANT);
            _request.bonusMinutes = 15;
            return true;
        }
        memset(&_result, 0, sizeof(_result));
        emit(SyncEvent::GRANT_SEND_FAILED);
    }

    // ---- Background work, held back after a failure ----

    if (!_backoff.ready(nowMs)) {
        return false;
    }

    if (_clock.isSyncDue() && !_clockGaveUp) {
        prepare(NetJob::SYNC_CLOCK);
        return true;
    }

    if (!haveChild || _authFailed) {
        return false;
    }

    if (_clock.isTrusted()) {
        // The record must describe today before an allowance is requested for it.
        if (_wantAllowance && _day.dateKey() == _clock.todayKey()) {
            prepare(NetJob::FETCH_ALLOWANCE);
            return true;
        }

        if (_wantSchedule) {
            prepare(NetJob::FETCH_SCHEDULE);
            return true;
        }

        if (_day.hasPendingGrant()) {
            bool due;
            if (isGrantPollActive()) {
                due = (nowMs - _grantLastPollMs) >= MORE_TIME_POLL_INTERVAL_MS;
            } else {
                due = !_grantPolledThisWake;
            }
            if (due) {
                _grantLastPollMs = nowMs;
                _grantPolledThisWake = true;
                prepare(NetJob::POLL_GRANT);
                copyText(_request.id, sizeof(_request.id), _day.pendingGrantId());
                return true;
            }
        }
    }

    // Tell the server a session is in progress. This is a courtesy to the
    // parent's view: nothing depends on it, and the finished session is
    // uploaded from the outbox whether or not this ever succeeds.
    if (_clock.isTrusted() && _day.sessionNeedsAnnouncing(_clock.now(), SESSION_ANNOUNCE_AFTER_SECS)) {
        ScreenTimer& timer = App::instance().timer();
        uint32_t minutes = (timer.getCurrentSessionSeconds() + 59) / 60;
        if (MINIMUM_SESSION_ENABLED && minutes < MINIMUM_SESSION_DURATION_SECONDS / 60) {
            minutes = MINIMUM_SESSION_DURATION_SECONDS / 60;  // Already certain to be charged
        }
        prepare(NetJob::PUSH_SESSION);
        _request.sessionStart = (int64_t)timer.getSessionStartTime();
        _request.durationMinutes = minutes;
        _request.sessionActive = true;
        _announceInFlight = _request.sessionStart;
        return true;
    }

    const OutboxEntry* entry = _outbox.front();
    if (entry != nullptr) {
        prepare(NetJob::PUSH_SESSION);
        copyText(_request.childId, sizeof(_request.childId), entry->childId);
        _request.sessionStart = entry->start;
        _request.durationMinutes = (entry->durationSeconds + 59) / 60;  // Rounded up
        _request.sessionActive = false;
        return true;
    }

    return false;
}

// ============================================================================
// Results
// ============================================================================

void SyncService::emit(SyncEvent event) {
    if (_listener != nullptr) {
        _listener->onSyncEvent(event, _result);
    }
}

void SyncService::finishRefresh(bool ok) {
    if (_refreshPending) {
        _refreshPending = false;
        emit(ok ? SyncEvent::REFRESH_DONE : SyncEvent::REFRESH_FAILED);
    }
}

void SyncService::noteFailure(uint32_t nowMs) {
    _backoff.fail(nowMs);
}

void SyncService::handle(uint32_t nowMs) {
    const NetResult& r = _result;
    bool ok = (r.error == NetError::OK);
    bool auth = (r.error == NetError::AUTH);
    bool rejected = (r.error == NetError::CLIENT || r.error == NetError::PARSE);

    Serial.printf("[Sync] Result job=%d error=%d http=%d\n", (int)r.job, (int)r.error, r.httpCode);

    // Any server response carries the time. Use it if the clock is not trusted.
    if (r.job != NetJob::SYNC_CLOCK && r.serverTime > 0 && !_clock.isTrusted()) {
        _clock.applyNetworkTime((time_t)r.serverTime, true);
        emit(SyncEvent::CLOCK_SYNCED);
    }

    if (auth && r.job != NetJob::PAIR_INIT && r.job != NetJob::PAIR_POLL) {
        if (!_authFailed) {
            _authFailed = true;
            emit(SyncEvent::AUTH_FAILED);
        }
    }

    switch (r.job) {
        case NetJob::SYNC_CLOCK:
            if (ok) {
                if (r.ntpTime > 0) {
                    _clock.applyNetworkTime((time_t)r.ntpTime, false);
                } else {
                    _clock.applyNetworkTime((time_t)r.serverTime, true);
                }
            }
            if (ok && _clock.isTrusted() && !_clock.isSyncDue()) {
                _backoff.success();
                emit(SyncEvent::CLOCK_SYNCED);
            } else {
                noteFailure(nowMs);
                if (_clock.isTrusted()) {
                    // The clock is usable. Do not let a failed routine sync
                    // hold up the rest of the background work.
                    _clockGaveUp = true;
                } else {
                    finishRefresh(false);
                }
                emit(SyncEvent::CLOCK_FAILED);
            }
            break;

        case NetJob::FETCH_ALLOWANCE:
            if (ok) {
                ClosedSession closed = _day.applyServerAllowance(r.allowanceMinutes, r.unlimited, _clock.now());
                if (closed.valid) {
                    _outbox.push(closed.start, closed.durationSeconds,
                                 AppState::getInstance().getSession().selectedChildId);
                    _outboxDirty = true;
                }
                _wantAllowance = false;
                _backoff.success();
                emit(SyncEvent::ALLOWANCE_UPDATED);
                finishRefresh(true);
            } else {
                if (rejected) {
                    // The server answered but not usefully. Try again next wake.
                    _wantAllowance = false;
                } else {
                    noteFailure(nowMs);
                }
                emit(SyncEvent::ALLOWANCE_FAILED);
                finishRefresh(false);
            }
            break;

        case NetJob::FETCH_SCHEDULE:
            if (ok) {
                _day.applyWeekSchedule(r.weekMinutes);
                _wantSchedule = false;
            } else if (rejected || auth) {
                _wantSchedule = false;
            } else {
                noteFailure(nowMs);
            }
            break;

        case NetJob::PUSH_SESSION:
            if (_announceInFlight != 0) {
                // Answer to an "in progress" report, not to an outbox upload.
                int64_t announced = _announceInFlight;
                _announceInFlight = 0;
                if (ok || rejected) {
                    _day.markSessionAnnounced(announced);  // Done, or not worth retrying
                    if (ok) _backoff.success();
                } else if (!auth) {
                    noteFailure(nowMs);
                }
                break;
            }
            if (ok || rejected) {
                // Accepted, or refused in a way a retry cannot fix.
                if (rejected) {
                    Serial.printf("[Sync] Server refused a session (HTTP %d) - dropping it\n", r.httpCode);
                }
                _outbox.pop();
                _outboxDirty = true;
                _backoff.success();
            } else if (!auth) {
                noteFailure(nowMs);
            }
            break;

        case NetJob::REQUEST_GRANT:
            if (ok) {
                _day.setPendingGrant(r.id, _clock.now());
                _grantLastPollMs = nowMs;
                _grantPolledThisWake = true;
                emit(SyncEvent::GRANT_SENT);
            } else {
                emit(SyncEvent::GRANT_SEND_FAILED);
            }
            break;

        case NetJob::POLL_GRANT:
            if (strcmp(r.id, _day.pendingGrantId()) != 0) {
                break;  // Answer to a request that is no longer current
            }
            if (ok && r.granted) {
                _day.clearPendingGrant();
                _wantAllowance = true;  // The server's figure is authoritative
                emit(SyncEvent::GRANT_GRANTED);
            } else if (ok && r.denied) {
                _day.clearPendingGrant();
                emit(SyncEvent::GRANT_DENIED);
            } else if (rejected) {
                _day.clearPendingGrant();
            }
            break;

        case NetJob::PAIR_INIT:
            if (ok) {
                copyText(_pairCode, sizeof(_pairCode), r.id);
                _pairStartMs = nowMs;
                _pairLastPollMs = nowMs;
                emit(SyncEvent::PAIR_CODE);
            } else {
                emit(SyncEvent::PAIR_FAILED);
            }
            break;

        case NetJob::PAIR_POLL:
            if (_pairCode[0] == '\0' || strcmp(r.id, _pairCode) != 0) {
                break;  // Pairing was stopped or restarted meanwhile
            }
            if (ok && r.granted) {
                _pairCode[0] = '\0';
                _authFailed = false;
                emit(SyncEvent::PAIR_SUCCESS);
            } else if (ok && r.expired) {
                _pairCode[0] = '\0';
                emit(SyncEvent::PAIR_EXPIRED);
            } else if (rejected || auth) {
                _pairCode[0] = '\0';
                emit(SyncEvent::PAIR_FAILED);
            }
            // Otherwise still pending, or a network blip: keep polling until the timeout.
            break;

        case NetJob::FETCH_FAMILY:
            emit(ok ? SyncEvent::FAMILY_LOADED : SyncEvent::FAMILY_FAILED);
            break;

        default:
            break;
    }
}
