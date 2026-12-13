/**
 * main_screen.cpp - Main Screen implementation
 *
 * A view: it draws the timer state held by App and turns button presses
 * into App actions. It does no network I/O and makes no decisions about
 * the day, the allowance or the clock.
 */

#include <M5Unified.h>
#include "screens/main_screen.h"
#include "screen_manager.h"
#include "app.h"
#include "app_state.h"
#include "sound.h"
#include "config.h"
#include "dialog.h"
#include <Arduino.h>

// ============================================================================
// Constructor
// ============================================================================

MainScreen::MainScreen(M5GFX& display, UI& ui)
    : _display(display)
    , _timer(App::instance().timer())
    , _ui(ui)
    , _screenManager(nullptr)
    , _lastDisplayUpdateMs(0)
{
}

void MainScreen::setScreenManager(ScreenManager* manager) {
    _screenManager = manager;
}

// ============================================================================
// Screen Lifecycle
// ============================================================================

void MainScreen::onEnter() {
    Serial.println("[MainScreen] onEnter");
    setupMenu();
    _menu.hide();
    drawFullScreen();
}

void MainScreen::onExit() {
    Serial.println("[MainScreen] onExit");
    _menu.hide();
    destroyMenu();
}

void MainScreen::onResume() {
    Serial.println("[MainScreen] onResume");
    setupMenu();
    _menu.hide();
    drawFullScreen();
}

void MainScreen::update() {
    // The timer itself is advanced by App. This only refreshes the display.
    uint32_t now = millis();
    if (!_menu.isVisible() && (now - _lastDisplayUpdateMs >= TIMER_UPDATE_INTERVAL_MS)) {
        if (_ui.needsFullRedraw()) {
            drawFullScreen();
        } else {
            updateDynamicElements();
        }
        _lastDisplayUpdateMs = now;
    }
}

void MainScreen::draw() {
    drawFullScreen();
}

void MainScreen::onAppEvent(AppEvent event, const NetResult* result) {
    if (event == AppEvent::STATE_CHANGED && !_menu.isVisible()) {
        drawFullScreen();
    }
}

// ============================================================================
// Input Handling
// ============================================================================

void MainScreen::onButtonA() {
    if (_menu.isVisible()) {
        Serial.println("[MainScreen] Button A - activating menu item");

        _ui.flashMenuItem(_menu, _menu.getSelectedIndex());
        M5.delay(MENU_FLASH_DURATION_MS);

        // Activation may navigate to another screen.
        _menu.activateSelected();

        if (_screenManager &&
            _screenManager->getCurrentScreenType() != ScreenType::MAIN) {
            return;
        }

        _menu.hide();

        // An action may have opened a dialog, which draws itself.
        if (_screenManager && _screenManager->isDialogVisible()) {
            return;
        }
        drawFullScreen();
    } else {
        Serial.println("[MainScreen] Button A - toggling timer");
        playButtonBeep();
        toggleTimer();
        if (_screenManager && _screenManager->isDialogVisible()) {
            return;
        }
        updateDynamicElements();
    }
}

void MainScreen::onButtonB() {
    if (_menu.isVisible()) {
        _menu.selectNext();
        _ui.drawMenu(_menu);
    } else {
        Serial.println("[MainScreen] Button B - opening menu");
        _menu.show();
        _ui.drawMenu(_menu);
    }
}

void MainScreen::onButtonPower() {
    if (_menu.isVisible()) {
        Serial.println("[MainScreen] Power - closing menu");
        _menu.hide();
        drawFullScreen();
    }
}

void MainScreen::onButtonPowerHold() {
    Serial.println("[MainScreen] Power hold - powering off");
    App::instance().powerOff();
}

// ============================================================================
// Timer Control
// ============================================================================

bool MainScreen::startTimer() {
    App& app = App::instance();

    switch (app.startBlock()) {
        case StartBlock::NONE:
            break;

        case StartBlock::EXPIRED:
            Serial.println("[MainScreen] Cannot start - time expired");
            playErrorBeep();
            showTimeUpDialog();
            return false;

        case StartBlock::CLOCK_NOT_SET:
            Serial.println("[MainScreen] Cannot start - clock not set");
            playErrorBeep();
            if (_screenManager) {
                _screenManager->showInfoDialog(
                    "Needs WiFi",
                    "The clock needs setting. Take me near your home WiFi and I will sort it out.",
                    "OK");
            }
            return false;

        case StartBlock::NO_ALLOWANCE:
            Serial.println("[MainScreen] Cannot start - allowance not known");
            playErrorBeep();
            if (_screenManager) {
                _screenManager->showInfoDialog(
                    "Needs WiFi",
                    "I don't know today's screen time yet. Take me near your home WiFi.",
                    "OK");
            }
            return false;

        case StartBlock::UNLIMITED:
            Serial.println("[MainScreen] Cannot start - unlimited allowance");
            playErrorBeep();
            return false;
    }

    if (app.startSession()) {
        Serial.println("[MainScreen] Timer started");
        return true;
    }

    playErrorBeep();
    return false;
}

void MainScreen::stopTimer(uint32_t minimumDuration) {
    // Saving is local and fast. The upload happens in the background.
    App::instance().stopSession(minimumDuration);
    drawFullScreen();
}

void MainScreen::toggleTimer() {
    App& app = App::instance();

    if (_timer.isRunning()) {
        uint32_t currentSessionSecs = _timer.getCurrentSessionSeconds();

        // A very short session is treated as an accidental start.
        if (currentSessionSecs < MISTAKEN_SESSION_DURATION_SECS) {
            app.abortSession();
            Serial.printf("[MainScreen] Mistaken session aborted (%lu sec)\n",
                          (unsigned long)currentSessionSecs);
            _ui.showNotification("Cancelled", 100);
            return;
        }

        if (MINIMUM_SESSION_ENABLED && currentSessionSecs < MINIMUM_SESSION_DURATION_SECONDS) {
            uint32_t minMinutes = MINIMUM_SESSION_DURATION_SECONDS / 60;
            char message[128];
            snprintf(message, sizeof(message),
                "If you stop now you will still lose %lu minutes screen time (the minimum) - OK to carry on?",
                (unsigned long)minMinutes);

            if (_screenManager) {
                _screenManager->showConfirmDialog(
                    "Warning",
                    message,
                    "Don't pause",  // Button 1 - keep running (also the result if the dialog is abandoned)
                    "OK",           // Button 2 - stop
                    MainScreen::onMinimumSessionDialogResult,
                    this
                );
            }
            return;
        }
        stopTimer();
    } else {
        startTimer();
    }
}

bool MainScreen::isTimerRunning() const {
    return _timer.isRunning();
}

// ============================================================================
// Menu State
// ============================================================================

bool MainScreen::isMenuVisible() const {
    return _menu.isVisible();
}

// ============================================================================
// Drawing
// ============================================================================

void MainScreen::drawFullScreen() {
    AppState& state = AppState::getInstance();
    const UserSession& session = state.getSession();

    _ui.drawMainScreen(
        _timer,
        state.getDisplayName(),
        state.getAvatarInitial(),
        session.selectedChildAvatarName,
        _timer.isRunning(),
        state.getNetworkStatus()
    );

    drawStatusBanner();
}

void MainScreen::drawStatusBanner() {
    const char* text = App::instance().statusBanner();
    if (text == nullptr) {
        return;
    }

    _display.startWrite();

    int bannerHeight = 20;
    int bannerY = SCREEN_HEIGHT - bannerHeight;

    _display.fillRect(0, bannerY, SCREEN_WIDTH, bannerHeight, COLOR_ACCENT_WARNING);
    _display.setTextColor(TFT_BLACK);
    _display.setTextDatum(middle_center);
    _display.setFont(&fonts::Font0);
    _display.drawString(text, SCREEN_WIDTH / 2, bannerY + bannerHeight / 2);
    _display.setTextDatum(top_left);

    _display.endWrite();
    _display.display();
}

void MainScreen::updateDynamicElements() {
    _ui.updateDynamicElements(_timer, _timer.isRunning());
}

// ============================================================================
// Dialogs
// ============================================================================

void MainScreen::showTimeUpDialog() {
    if (App::instance().day().unlimited()) {
        return;
    }

    if (_screenManager) {
        _screenManager->showConfirmDialog(
            "Time's Up!",
            "You're out of time for today. Take a break!",
            "OK",
            "More Time",
            MainScreen::onTimeUpDialogResult,
            this
        );
    }
}

void MainScreen::onTimeUpDialogResult(DialogResult result, void* userData) {
    MainScreen* self = static_cast<MainScreen*>(userData);
    if (self == nullptr) return;

    if (result == DialogResult::BUTTON_2) {
        Serial.println("[MainScreen] More time requested from dialog");
        self->requestMoreTime();
    }
}

void MainScreen::onMinimumSessionDialogResult(DialogResult result, void* userData) {
    MainScreen* self = static_cast<MainScreen*>(userData);
    if (self == nullptr) return;

    if (result == DialogResult::BUTTON_2) {
        Serial.println("[MainScreen] Stop confirmed, minimum session applies");
        self->stopTimer(MINIMUM_SESSION_DURATION_SECONDS);
    } else {
        Serial.println("[MainScreen] Stop cancelled, timer continues");
    }
}

// ============================================================================
// Request More Time
// ============================================================================

void MainScreen::requestMoreTime() {
    App& app = App::instance();

    if (app.day().unlimited()) {
        if (_screenManager) {
            _screenManager->showInfoDialog(
                "Unlimited Time",
                "You already have unlimited screen time today. No need to request more!",
                "OK"
            );
        }
        return;
    }

    if (app.isGrantPending()) {
        _ui.showNotification("Request pending...", 1500);
        return;
    }

    if (!app.clock().isTrusted()) {
        _ui.showNotification("Needs WiFi first", 1500);
        return;
    }

    // The outcome arrives later as a notification from App.
    app.requestMoreTime();
    _ui.showNotification("Asking...", 500);
}

// ============================================================================
// Menu Setup and Actions
// ============================================================================

void MainScreen::setupMenu() {
    _menu.clear();

    _menu.addItem("Ask for more time", onMenuRequestMoreTime, this, true);
    _menu.addItem("Refresh", onMenuRefreshSync, this, true);
    _menu.addItem("Settings", onMenuSettings, this, true);
    _menu.addItem("Parent Menu", onMenuParent, this, true);
    _menu.addItem("Sleep now", onMenuSleepNow, this, true);
}

void MainScreen::destroyMenu() {
    _menu.clear();
}

void MainScreen::onMenuRefreshSync(int itemIndex, void* userData) {
    MainScreen* self = static_cast<MainScreen*>(userData);
    if (self) self->doRefreshSync();
}

void MainScreen::onMenuRequestMoreTime(int itemIndex, void* userData) {
    MainScreen* self = static_cast<MainScreen*>(userData);
    if (self) self->requestMoreTime();
}

void MainScreen::onMenuSleepNow(int itemIndex, void* userData) {
    MainScreen* self = static_cast<MainScreen*>(userData);
    if (self) self->doSleepNow();
}

void MainScreen::onMenuSettings(int itemIndex, void* userData) {
    MainScreen* self = static_cast<MainScreen*>(userData);
    if (self) self->doSettings();
}

void MainScreen::onMenuParent(int itemIndex, void* userData) {
    MainScreen* self = static_cast<MainScreen*>(userData);
    if (self) self->doParent();
}

void MainScreen::doSettings() {
    if (_screenManager) {
        _screenManager->navigateTo(ScreenType::SETTINGS);
    }
}

void MainScreen::doParent() {
    if (_screenManager) {
        _screenManager->navigateTo(ScreenType::PARENT);
    }
}

void MainScreen::doRefreshSync() {
    Serial.println("[MainScreen] Refresh requested");
    // Runs in the background. App reports "Synced" or "Sync failed".
    App::instance().requestRefresh();
    _ui.showNotification("Syncing...", 500);
}

void MainScreen::doSleepNow() {
    Serial.println("[MainScreen] Sleep now requested");
    App::instance().requestSleep(true);
}
