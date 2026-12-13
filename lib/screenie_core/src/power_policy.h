/**
 * power_policy.h - The one place that decides whether the device may sleep.
 *
 * The inactivity timer always runs. Other parts of the app can ask for the
 * device to stay awake, but only with a deadline, so nothing can keep it
 * awake indefinitely. Dialogs and menus are deliberately not reasons.
 */
#ifndef POWER_POLICY_H
#define POWER_POLICY_H

#include <stdint.h>

enum class AwakeReason : uint8_t {
    NETWORK_BUSY = 0,   // A network request is in flight
    POLLING,            // Waiting for pairing or a "more time" answer
    COUNT
};

class PowerPolicy {
public:
    /**
     * @param inactivityMs          Sleep after this long without a button press
     * @param minRemainingSeconds   Never sleep while the timer runs with less than this left
     */
    PowerPolicy(uint32_t inactivityMs, uint32_t minRemainingSeconds)
        : _inactivityMs(inactivityMs)
        , _minRemainingSeconds(minRemainingSeconds)
        , _lastActivityMs(0)
    {
        for (int i = 0; i < (int)AwakeReason::COUNT; i++) {
            _held[i] = false;
            _deadlineMs[i] = 0;
        }
    }

    /** Record user activity (button press, or boot). */
    void activity(uint32_t nowMs) { _lastActivityMs = nowMs; }

    /** Stay awake for this reason until released, but for no longer than maxMs from now. */
    void hold(AwakeReason reason, uint32_t nowMs, uint32_t maxMs) {
        _held[(int)reason] = true;
        _deadlineMs[(int)reason] = nowMs + maxMs;
    }

    void release(AwakeReason reason) { _held[(int)reason] = false; }

    bool isHeld(AwakeReason reason, uint32_t nowMs) const {
        // Signed difference keeps this correct when millis() wraps.
        return _held[(int)reason] && (int32_t)(_deadlineMs[(int)reason] - nowMs) > 0;
    }

    /** True when the timer is close enough to expiry that sleep must be refused. */
    bool timerBlocksSleep(bool timerRunning, uint32_t remainingSeconds) const {
        return timerRunning && remainingSeconds < _minRemainingSeconds;
    }

    /** Should the device go to sleep now because nobody is using it? */
    bool shouldAutoSleep(uint32_t nowMs, bool timerRunning, uint32_t remainingSeconds) const {
        if ((uint32_t)(nowMs - _lastActivityMs) < _inactivityMs) return false;
        if (timerBlocksSleep(timerRunning, remainingSeconds)) return false;
        for (int i = 0; i < (int)AwakeReason::COUNT; i++) {
            if (isHeld((AwakeReason)i, nowMs)) return false;
        }
        return true;
    }

private:
    uint32_t _inactivityMs;
    uint32_t _minRemainingSeconds;
    uint32_t _lastActivityMs;
    bool _held[(int)AwakeReason::COUNT];
    uint32_t _deadlineMs[(int)AwakeReason::COUNT];
};

/**
 * Backoff - Delay between retries of background network work.
 */
class Backoff {
public:
    Backoff() : _failures(0), _nextAttemptMs(0), _waiting(false) {}

    bool ready(uint32_t nowMs) const {
        return !_waiting || (int32_t)(nowMs - _nextAttemptMs) >= 0;
    }

    void success() {
        _failures = 0;
        _waiting = false;
    }

    void fail(uint32_t nowMs) {
        static const uint32_t DELAYS_MS[] = {5000, 15000, 30000, 60000};
        uint8_t index = _failures < 3 ? _failures : 3;
        if (_failures < 255) _failures++;
        _nextAttemptMs = nowMs + DELAYS_MS[index];
        _waiting = true;
    }

    /** Forget past failures (the user asked for a retry). */
    void reset() { success(); }

    uint8_t failures() const { return _failures; }

private:
    uint8_t _failures;
    uint32_t _nextAttemptMs;
    bool _waiting;
};

#endif // POWER_POLICY_H
