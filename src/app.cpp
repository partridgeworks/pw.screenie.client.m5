/**
 * app.cpp - Application controller.
 */
#include "app.h"

#include <Arduino.h>
#include <M5Unified.h>
#include <LittleFS.h>
#include <esp_sleep.h>
#include <driver/gpio.h>
#include <string.h>

#include "app_state.h"
#include "config.h"
#include "core_time.h"
#include "persistence.h"
#include "screen_manager.h"
#include "sound.h"
#include "ui.h"
#include "screens/brightness_screen.h"
#include "screens/login_screen.h"
#include "screens/main_screen.h"
#include "screens/parent_screen.h"
#include "screens/select_child_screen.h"
#include "screens/settings_screen.h"
#include "screens/sync_screen.h"
#include "screens/system_info_screen.h"

static constexpr uint32_t BATTERY_UPDATE_INTERVAL_MS = 5 * 60 * 1000;

App& App::instance() {
    static App app;
    return app;
}

App::App()
    : _day(_timer)
    , _sync(_clock, _day, _outbox)
    , _power(AUTO_SLEEP_DURATION_SECS * 1000UL, SLEEP_MIN_REMAINING_SECS)
    , _ui(nullptr)
    , _screens(nullptr)
    , _mainScreen(nullptr)
    , _outboxDirty(false)
    , _lowBattery(false)
    , _netWasBusy(false)
    , _expiryNoticePending(false)
    , _lastWifiStatus((uint8_t)NetworkStatus::DISCONNECTED)
    , _lastSecondMs(0)
    , _lastBatteryMs(0)
{
    _outbox.clear();
}

// ============================================================================
// Startup
// ============================================================================

void App::begin() {
    Serial.begin(115200);
    delay(100);
    Serial.println("=========================================");
    Serial.printf("  %s %s - starting\n", APP_NAME, APP_VERSION);
    Serial.println("=========================================");

    auto cfg = M5.config();
    cfg.internal_spk = true;
    cfg.external_rtc = true;
    M5.begin(cfg);

    if (M5.Display.width() < M5.Display.height()) {
        M5.Display.setRotation(M5.Display.getRotation() ^ 1);
    }

    bool wokeFromSleep = (esp_sleep_get_wakeup_cause() != ESP_SLEEP_WAKEUP_UNDEFINED);
    if (wokeFromSleep) {
        Serial.println("[App] Woke from deep sleep");
        gpio_hold_dis((gpio_num_t)POWER_HOLD_GPIO_NUM);
        gpio_deep_sleep_hold_dis();
    } else {
        Serial.println("[App] Cold boot");
    }

    if (!LittleFS.begin(true)) {
        Serial.println("[App] ERROR: LittleFS failed - avatars will not be available");
    }

    if (!wokeFromSleep) {
        M5.Display.clear();
        File splash = LittleFS.open("/logos/splash.png", "r");
        if (splash) {
            M5.Display.drawPng(&splash, 68, 22);
            splash.close();
        }
        M5.Display.display();
        delay(2000);
    }

    _ui = new UI(M5.Display);
    _ui->begin();
    soundBegin();

    // ---- Stored state ----
    PersistenceManager& persistence = PersistenceManager::getInstance();
    if (!persistence.begin()) {
        Serial.println("[App] WARNING: persistence unavailable - nothing will be remembered");
    }
    AppState::getInstance().loadFromPersistence();
    BrightnessScreen::applyStoredBrightness();

    // The clock decides how far the stored record can be acted on.
    _clock.begin();

    DayRecord record;
    if (persistence.loadDayRecord(record)) {
        _day.load(record);
    } else {
        Serial.println("[App] No stored day record");
    }
    if (!persistence.loadOutbox(_outbox)) {
        _outbox.clear();
    }
    Serial.printf("[App] %d session(s) waiting to upload\n", _outbox.count);

    if (_clock.isTrusted()) {
        reconcileDay();
        planBackgroundSync();
    } else {
        Serial.println("[App] Clock not trusted - day state is on hold until it is set");
    }
    resetWarningThresholds(_timer.calculateRemainingSeconds());

    // ---- Network ----
    if (!_sync.begin(this)) {
        Serial.println("[App] ERROR: network task did not start");
    }

    // ---- Screens ----
    createScreens();

    ScreenType initial = AppState::getInstance().determineInitialScreen();
    _screens->navigateTo(initial);

    if (initial == ScreenType::MAIN && _timer.isExpired() &&
        _day.allowanceKnown() && !_day.unlimited() &&
        (wokeFromSleep || _expiryNoticePending)) {
        playErrorBeep();
        _mainScreen->showTimeUpDialog();
    }
    _expiryNoticePending = false;

    if (wokeFromSleep) {
        M5.Speaker.tone(1100, 50);
    } else {
        M5.Speaker.tone(880, 100);
        M5.delay(100);
        M5.Speaker.tone(1100, 100);
    }

    uint32_t nowMs = millis();
    _power.activity(nowMs);
    _lastSecondMs = nowMs;
    _lastBatteryMs = nowMs;
    updateBattery();

    Serial.println("[App] Setup complete");
}

void App::createScreens() {
    _screens = new ScreenManager(M5.Display);
    _screens->begin();

    _mainScreen = new MainScreen(M5.Display, *_ui);
    _mainScreen->setScreenManager(_screens);
    _screens->registerScreen(ScreenType::MAIN, _mainScreen);

    LoginScreen* login = new LoginScreen(M5.Display);
    login->setScreenManager(_screens);
    _screens->registerScreen(ScreenType::LOGIN, login);

    SelectChildScreen* selectChild = new SelectChildScreen(M5.Display);
    selectChild->setScreenManager(_screens);
    _screens->registerScreen(ScreenType::SELECT_CHILD, selectChild);

    SyncScreen* syncScreen = new SyncScreen(M5.Display);
    syncScreen->setScreenManager(_screens);
    _screens->registerScreen(ScreenType::SYNC_PROGRESS, syncScreen);

    SystemInfoScreen* systemInfo = new SystemInfoScreen(M5.Display);
    systemInfo->setScreenManager(_screens);
    _screens->registerScreen(ScreenType::SYSTEM_INFO, systemInfo);

    SettingsScreen* settings = new SettingsScreen(M5.Display, *_ui);
    settings->setScreenManager(_screens);
    _screens->registerScreen(ScreenType::SETTINGS, settings);

    BrightnessScreen* brightness = new BrightnessScreen(M5.Display);
    brightness->setScreenManager(_screens);
    _screens->registerScreen(ScreenType::BRIGHTNESS, brightness);

    ParentScreen* parent = new ParentScreen(M5.Display, *_ui);
    parent->setScreenManager(_screens);
    _screens->registerScreen(ScreenType::PARENT, parent);
}

// ============================================================================
// Main loop
// ============================================================================

void App::tick() {
    M5.update();
    uint32_t nowMs = millis();

    // ---- Buttons ----
    if (M5.BtnA.wasClicked()) {
        _power.activity(nowMs);
        _screens->handleButtonA();
    }
    if (M5.BtnB.wasClicked()) {
        _power.activity(nowMs);
        _screens->handleButtonB();
    }
    if (M5.BtnPWR.wasClicked()) {
        _power.activity(nowMs);
        _screens->handleButtonPower();
    }
    if (M5.BtnPWR.wasHold()) {
        _power.activity(nowMs);
        _screens->handleButtonPowerHold();
    }

    // ---- Network results and next job ----
    _sync.tick(nowMs);

    // ---- Timer and day ----
    checkTimer();
    if (nowMs - _lastSecondMs >= 1000) {
        _lastSecondMs = nowMs;
        onSecond(nowMs);
    }

    // ---- Screen ----
    _screens->update();
    _screens->draw();

    // ---- Battery ----
    if (nowMs - _lastBatteryMs >= BATTERY_UPDATE_INTERVAL_MS) {
        _lastBatteryMs = nowMs;
        updateBattery();
    }

    // ---- Sleep ----
    // Reasons to stay awake are refreshed here. Each has its own upper bound:
    // a request has timeouts, pairing and grant polling have fixed windows.
    nowMs = millis();
    bool busy = _sync.isBusy();
    if (busy && !_netWasBusy) {
        _power.hold(AwakeReason::NETWORK_BUSY, nowMs, NET_BUSY_MAX_AWAKE_MS);
    } else if (!busy && _netWasBusy) {
        _power.release(AwakeReason::NETWORK_BUSY);
    }
    _netWasBusy = busy;

    if (_sync.isPairing() || _sync.isGrantPollActive()) {
        _power.hold(AwakeReason::POLLING, nowMs, 2000);
    }

    if (_power.shouldAutoSleep(nowMs, _timer.isRunning(), _timer.calculateRemainingSeconds())) {
        Serial.println("[App] Inactive - going to sleep");
        requestSleep(false);
        // Only reached if sleep was refused. Do not retry on every loop.
        _power.activity(millis() - (AUTO_SLEEP_DURATION_SECS * 1000UL) + 5000UL);
    }

    M5.delay(10);
}

void App::checkTimer() {
    if (!_timer.isRunning()) {
        return;
    }

    // Capture the session before update(), which clears it on expiry.
    int64_t start = (int64_t)_timer.getSessionStartTime();
    uint32_t duration = _timer.getCurrentSessionSeconds();
    uint32_t completed = _timer.getCompletedSessionsSeconds();
    uint32_t allowance = _timer.getTotalAllowance();

    _timer.update();
    checkAndPlayWarningBeeps(_timer.calculateRemainingSeconds(), _timer.isRunning());

    if (_timer.isExpired()) {
        uint32_t available = (allowance > completed) ? (allowance - completed) : 0;
        if (duration > available) {
            duration = available;
        }
        queueSession(start, duration);
        onTimerExpired();
    }
}

void App::onSecond(uint32_t nowMs) {
    if (_clock.isTrusted()) {
        reconcileDay();
    }

    // Header WiFi icon
    uint8_t wifi = (uint8_t)_sync.wifiStatus();
    if (wifi != _lastWifiStatus) {
        _lastWifiStatus = wifi;
        AppState::getInstance().setNetworkStatus((NetworkStatus)wifi);
        if (_screens->getCurrentScreenType() == ScreenType::MAIN && !_screens->hasActiveOverlay()) {
            _ui->updateNetworkStatus((NetworkStatus)wifi);
        }
    }

    persist();
}

void App::reconcileDay() {
    ReconcileResult result = _day.reconcile(_clock.now());

    if (result.closed.valid) {
        queueSession(result.closed.start, result.closed.durationSeconds);
    }

    if (result.dayChanged) {
        Serial.println("[App] New day");
        resetWarningThresholds(_timer.calculateRemainingSeconds());
        _sync.wantAllowance();
        _sync.wantSchedule();
        notifyStateChanged();
    }

    if (result.expiredWhileAway) {
        Serial.println("[App] Session ran out while the device was asleep or off");
        if (_screens == nullptr) {
            _expiryNoticePending = true;  // Still starting up: shown once the screen exists
        } else {
            onTimerExpired();
        }
    }

    if (result.dayChanged || result.closed.valid || result.expiredWhileAway) {
        persist(true);
    }
}

void App::planBackgroundSync() {
    AppState& appState = AppState::getInstance();
    if (!appState.isLoggedIn() || !appState.hasSelectedChild()) {
        return;
    }

    int64_t age = (int64_t)_clock.now() - _day.allowanceFetchedAt();
    bool refreshDue = (age < 0) || (age > (int64_t)ALLOWANCE_REFRESH_INTERVAL_SECS);

    if (!_day.allowanceKnown() || _day.allowanceStale() || refreshDue || _day.hasPendingGrant()) {
        _sync.wantAllowance();
    }
    if (!_day.weekScheduleComplete()) {
        _sync.wantSchedule();
    }
}

void App::onTimerExpired() {
    Serial.println("[App] Screen time used up");
    persist(true);
    playExpiryAlarm();
    notifyStateChanged();
}

void App::queueSession(int64_t start, uint32_t durationSeconds) {
    const char* childId = AppState::getInstance().getSession().selectedChildId;
    if (start <= 0 || durationSeconds == 0 || childId[0] == '\0') {
        return;
    }
    Serial.printf("[App] Session queued for upload: start=%lld duration=%lus\n",
                  (long long)start, (unsigned long)durationSeconds);
    _outbox.push(start, durationSeconds, childId);
    _outboxDirty = true;
}

void App::persist(bool force) {
    PersistenceManager& persistence = PersistenceManager::getInstance();
    if (force || _day.isDirty()) {
        persistence.saveDayRecord(_day.record());
        _day.clearDirty();
    }
    bool syncDirty = _sync.takeOutboxDirty();
    if (force || _outboxDirty || syncDirty) {
        persistence.saveOutbox(_outbox);
        _outboxDirty = false;
    }
}

void App::notifyStateChanged() {
    if (_screens != nullptr) {
        _screens->notify(AppEvent::STATE_CHANGED);
    }
}

void App::toast(const char* message, uint32_t durationMs) {
    // Only over the main screen, and never on top of a dialog or menu.
    if (_screens == nullptr || _screens->getCurrentScreenType() != ScreenType::MAIN ||
        _screens->hasActiveOverlay()) {
        return;
    }
    _ui->showNotification(message, durationMs);
}

void App::updateBattery() {
    int level = M5.Power.getBatteryLevel();
    bool low = (level >= 0 && level <= LOW_BATTERY_PERCENT);
    bool changed = (low != _lowBattery);
    _lowBattery = low;

    if (_screens != nullptr && _screens->getCurrentScreenType() == ScreenType::MAIN &&
        !_screens->hasActiveOverlay()) {
        if (changed) {
            notifyStateChanged();
        } else {
            _ui->updateBatteryIndicator();
        }
    }
}

// ============================================================================
// Session control
// ============================================================================

StartBlock App::startBlock() {
    if (!_clock.isTrusted()) return StartBlock::CLOCK_NOT_SET;
    if (!_day.allowanceKnown()) return StartBlock::NO_ALLOWANCE;
    if (_day.unlimited()) return StartBlock::UNLIMITED;
    if (_timer.isExpired() || _timer.calculateRemainingSeconds() == 0) return StartBlock::EXPIRED;
    return StartBlock::NONE;
}

bool App::startSession() {
    if (startBlock() != StartBlock::NONE) {
        return false;
    }
    if (!_timer.start()) {
        return false;
    }
    // Saved immediately, so a crash or loss of power cannot lose the session.
    persist(true);
    return true;
}

void App::stopSession(uint32_t minimumDurationSeconds) {
    if (!_timer.isRunning()) {
        return;
    }
    int64_t start = (int64_t)_timer.getSessionStartTime();
    uint32_t actual = _timer.stop(minimumDurationSeconds);
    uint32_t counted = (actual < minimumDurationSeconds) ? minimumDurationSeconds : actual;

    queueSession(start, counted);
    persist(true);
}

void App::abortSession() {
    if (!_timer.isRunning()) {
        return;
    }
    _timer.abortSession();
    persist(true);
}

// ============================================================================
// Actions
// ============================================================================

void App::requestRefresh() {
    _sync.userRefresh();
}

void App::requestMoreTime() {
    _sync.requestMoreTime();
}

void App::completePairing(const char* apiKey, const char* username) {
    AppState& appState = AppState::getInstance();
    UserSession& session = appState.getSession();
    session.isLoggedIn = true;
    strncpy(session.apiKey, apiKey, sizeof(session.apiKey) - 1);
    session.apiKey[sizeof(session.apiKey) - 1] = '\0';
    strncpy(session.username, username, sizeof(session.username) - 1);
    session.username[sizeof(session.username) - 1] = '\0';
    appState.saveSessionToPersistence();
    _sync.clearAuthFailed();
}

void App::selectChild(const NetFamilyMember& child, const char* familyId) {
    AppState& appState = AppState::getInstance();
    UserSession& session = appState.getSession();

    bool changed = (strcmp(session.selectedChildId, child.id) != 0);
    if (changed) {
        // Close the outgoing child's session under their own id, then start clean.
        stopSession();
        _day.reset();
    }

    strncpy(session.selectedChildId, child.id, sizeof(session.selectedChildId) - 1);
    session.selectedChildId[sizeof(session.selectedChildId) - 1] = '\0';
    strncpy(session.selectedChildName, child.name, sizeof(session.selectedChildName) - 1);
    session.selectedChildName[sizeof(session.selectedChildName) - 1] = '\0';
    session.selectedChildInitial = child.initial;
    strncpy(session.selectedChildAvatarName, child.avatarName, sizeof(session.selectedChildAvatarName) - 1);
    session.selectedChildAvatarName[sizeof(session.selectedChildAvatarName) - 1] = '\0';
    if (familyId != nullptr && familyId[0] != '\0') {
        strncpy(session.familyId, familyId, sizeof(session.familyId) - 1);
        session.familyId[sizeof(session.familyId) - 1] = '\0';
    }
    appState.saveSessionToPersistence();

    _sync.clearAuthFailed();
    if (_clock.isTrusted()) {
        reconcileDay();
    }
    _sync.wantAllowance();
    _sync.wantSchedule();
    persist(true);
}

void App::logout() {
    Serial.println("[App] Logging out");
    if (_timer.isRunning()) {
        _timer.abortSession();
    }
    _sync.stopPairing();
    _sync.clearAuthFailed();

    AppState::getInstance().clearPersistence();
    _day.reset();
    _day.clearDirty();
    _outbox.clear();
    _outboxDirty = false;

    // A fresh pairing always starts with a fresh time sync.
    _clock.requestSync();
}

void App::resetConsumedToday() {
    // Close a running session properly first, so the server is not left
    // showing it as in progress.
    stopSession();
    _day.resetConsumed();
    resetWarningThresholds(_timer.calculateRemainingSeconds());
    persist(true);
}

// ============================================================================
// Status
// ============================================================================

const char* App::statusBanner() const {
    AppState& appState = AppState::getInstance();

    if (!isWifiConfigured()) return "WiFi not configured - see credentials.h";
    if (_sync.authFailed()) return "Not linked - use Parent Menu to re-pair";
    if (!_clock.isTrusted()) return "Needs WiFi to set the clock";
    if (appState.isLoggedIn() && appState.hasSelectedChild()) {
        if (!_day.allowanceKnown()) return "Needs WiFi to get today's time";
        if (_day.allowanceStale()) return "Offline - using saved allowance";
    }
    if (_sync.isGrantPollActive()) return "Asked for more time...";
    if (_lowBattery) return "Battery low - please charge";
    return nullptr;
}

// ============================================================================
// Network events
// ============================================================================

void App::onSyncEvent(SyncEvent event, const NetResult& result) {
    switch (event) {
        case SyncEvent::CLOCK_SYNCED:
            reconcileDay();
            resetWarningThresholds(_timer.calculateRemainingSeconds());
            planBackgroundSync();
            notifyStateChanged();
            break;

        case SyncEvent::ALLOWANCE_UPDATED:
            resetWarningThresholds(_timer.calculateRemainingSeconds());
            persist(true);
            notifyStateChanged();
            break;

        case SyncEvent::CLOCK_FAILED:
        case SyncEvent::ALLOWANCE_FAILED:
        case SyncEvent::AUTH_FAILED:
            notifyStateChanged();
            break;

        case SyncEvent::REFRESH_DONE:
            toast("Synced", 1000);
            notifyStateChanged();
            break;

        case SyncEvent::REFRESH_FAILED:
            toast("Sync failed", 1500);
            notifyStateChanged();
            break;

        case SyncEvent::GRANT_SENT:
            persist(true);
            toast("Request sent!", 1000);
            notifyStateChanged();
            break;

        case SyncEvent::GRANT_SEND_FAILED:
            toast("Request failed", 1500);
            notifyStateChanged();
            break;

        case SyncEvent::GRANT_GRANTED: {
            persist(true);
            // A "Time's Up" dialog is out of date now.
            if (_screens->isDialogVisible()) {
                _screens->dismissDialog();
            }
            char message[32];
            snprintf(message, sizeof(message), "+%lu min!", (unsigned long)result.bonusMinutes);
            playButtonBeep();
            toast(message, 2000);
            notifyStateChanged();
            break;
        }

        case SyncEvent::GRANT_DENIED:
            persist(true);
            toast("Request denied", 2000);
            notifyStateChanged();
            break;

        case SyncEvent::PAIR_CODE:
            _screens->notify(AppEvent::PAIR_CODE, &result);
            break;
        case SyncEvent::PAIR_FAILED:
            _screens->notify(AppEvent::PAIR_FAILED, &result);
            break;
        case SyncEvent::PAIR_EXPIRED:
            _screens->notify(AppEvent::PAIR_EXPIRED, &result);
            break;
        case SyncEvent::PAIR_SUCCESS:
            _screens->notify(AppEvent::PAIR_SUCCESS, &result);
            break;
        case SyncEvent::FAMILY_LOADED:
            _screens->notify(AppEvent::FAMILY_LOADED, &result);
            break;
        case SyncEvent::FAMILY_FAILED:
            _screens->notify(AppEvent::FAMILY_FAILED, &result);
            break;
    }
}

// ============================================================================
// Power
// ============================================================================

bool App::requestSleep(bool userInitiated) {
    bool running = _timer.isRunning();
    uint32_t remaining = _timer.calculateRemainingSeconds();

    if (_power.timerBlocksSleep(running, remaining)) {
        Serial.println("[App] Sleep refused: timer running with little time left");
        if (userInitiated) {
            _screens->showInfoDialog(
                "Cannot Sleep",
                "Screen time is almost up! The device will stay awake until time expires or you pause the timer.",
                "OK");
        }
        return false;
    }

    enterDeepSleep();
    return true;  // Not reached
}

void App::enterDeepSleep() {
    bool running = _timer.isRunning();
    uint32_t remaining = _timer.calculateRemainingSeconds();

    // The record on flash is all that is needed to carry on after waking.
    persist(true);

    _ui->showNotification("Going to sleep...", 0);
    M5.delay(1200);

    // If the timer is running, wake shortly before it expires.
    if (running) {
        uint32_t sleepSeconds = (remaining > SLEEP_WAKE_BEFORE_EXPIRY_SECS)
                                    ? (remaining - SLEEP_WAKE_BEFORE_EXPIRY_SECS) : 0;
        if (sleepSeconds < 10) sleepSeconds = 10;
        if (sleepSeconds > 24UL * 60 * 60) sleepSeconds = 24UL * 60 * 60;
        esp_sleep_enable_timer_wakeup((uint64_t)sleepSeconds * 1000000ULL);
        Serial.printf("[App] Will wake in %lu s\n", (unsigned long)sleepSeconds);
    }

    esp_sleep_enable_ext0_wakeup((gpio_num_t)BUTTON_A_GPIO_NUM, LOW);

    // Keep the power latch on while asleep.
    gpio_hold_en((gpio_num_t)POWER_HOLD_GPIO_NUM);
    gpio_deep_sleep_hold_en();

    Serial.println("[App] Entering deep sleep");
    Serial.flush();

    M5.Display.setBrightness(0);
    M5.Display.sleep();
    esp_deep_sleep_start();
}

void App::powerOff() {
    Serial.println("[App] Power off requested");
    // Count the running session before power is cut.
    stopSession();
    persist(true);

    _ui->showNotification("Powering off...", 0);
    M5.delay(700);
    M5.Power.powerOff();

    // Still running: the device is on USB power, where power-off has no effect.
    M5.delay(300);
    _ui->forceFullRedraw();
    if (_screens->getCurrentScreen() != nullptr) {
        _screens->getCurrentScreen()->draw();
    }
}
