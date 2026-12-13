/**
 * app.h - Application controller.
 *
 * App owns the services (clock, day state, sync, power) and makes every
 * decision that is not purely about drawing. Screens are views: they render
 * state, and call App for actions. Things that happen in the background
 * (the clock was set, the allowance changed, pairing completed) reach the
 * current screen through Screen::onAppEvent().
 *
 * The main loop is: read buttons, collect network results, run the
 * once-a-second checks (day change, timer expiry), update the screen,
 * decide whether to sleep.
 */
#ifndef APP_H
#define APP_H

#include <stdint.h>

#include "clock_service.h"
#include "day_state.h"
#include "net_types.h"
#include "outbox.h"
#include "power_policy.h"
#include "screen_timer.h"
#include "sync_service.h"

class UI;
class ScreenManager;
class MainScreen;

/** Why a session cannot be started right now. */
enum class StartBlock : uint8_t {
    NONE,
    CLOCK_NOT_SET,      // The date is unknown until WiFi is available
    NO_ALLOWANCE,       // Today's allowance has never been received
    UNLIMITED,          // No limit today, so nothing to time
    EXPIRED             // Out of time
};

class App : public SyncListener {
public:
    static App& instance();

    void begin();
    void tick();

    // ---- Services ----
    ScreenTimer& timer() { return _timer; }
    DayManager& day() { return _day; }
    ClockService& clock() { return _clock; }
    SyncService& sync() { return _sync; }

    // ---- Session control ----
    StartBlock startBlock();
    bool startSession();
    /** Stop the running session and queue it for upload. */
    void stopSession(uint32_t minimumDurationSeconds = 0);
    /** Stop the running session without counting it. */
    void abortSession();

    // ---- Actions ----
    void requestRefresh();
    void requestMoreTime();
    /** @return false if sleep was refused (timer close to expiry) */
    bool requestSleep(bool userInitiated);
    /** Save everything, then cut power. Only has an effect on battery. */
    void powerOff();
    /** Store credentials received from pairing. */
    void completePairing(const char* apiKey, const char* username);
    /** Make this child the one being tracked. */
    void selectChild(const NetFamilyMember& child, const char* familyId);
    /** Forget the pairing and all stored state. */
    void logout();
    /** Parent action: give back all of today's time. */
    void resetConsumedToday();

    // ---- Status ----
    /** One line describing anything the user should know, or nullptr. */
    const char* statusBanner() const;
    /** True while a recent "more time" request is still waiting for an answer. */
    bool isGrantPending() const { return _sync.isGrantPollActive(); }

    // SyncListener
    void onSyncEvent(SyncEvent event, const NetResult& result) override;

private:
    App();

    ScreenTimer _timer;
    DayManager _day;
    Outbox _outbox;
    ClockService _clock;
    SyncService _sync;
    PowerPolicy _power;

    UI* _ui;
    ScreenManager* _screens;
    MainScreen* _mainScreen;

    bool _outboxDirty;
    bool _lowBattery;
    bool _netWasBusy;
    bool _expiryNoticePending;
    uint8_t _lastWifiStatus;
    uint32_t _lastSecondMs;
    uint32_t _lastBatteryMs;

    void createScreens();
    void reconcileDay();
    void planBackgroundSync();
    void checkTimer();
    void onSecond(uint32_t nowMs);
    void onTimerExpired();
    void queueSession(int64_t start, uint32_t durationSeconds);
    void persist(bool force = false);
    void notifyStateChanged();
    void toast(const char* message, uint32_t durationMs);
    void updateBattery();
    void enterDeepSleep();
};

#endif // APP_H
