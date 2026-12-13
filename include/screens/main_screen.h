/**
 * main_screen.h - Main Screen for Screen Time Tracker
 * 
 * The primary screen displaying the countdown timer, progress bar,
 * and avatar. Handles timer control and menu interaction.
 * 
 * This screen owns its dropdown menu and defines all menu actions.
 * 
 * @author Screen Time Tracker
 * @version 1.0
 */

#ifndef MAIN_SCREEN_H
#define MAIN_SCREEN_H

#include <time.h>
#include "../screen.h"
#include "screen_timer.h"
#include "../menu.h"
#include "../ui.h"
#include "../dialog.h"

// Forward declarations
class ScreenManager;

/**
 * MainScreen - Primary screen time display
 * 
 * Shows:
 * - Header with date and network status
 * - Large countdown timer
 * - Avatar with status ring
 * - Progress bar
 * 
 * Handles:
 * - Timer start/stop via Button A
 * - Menu access via Button B
 * - Menu navigation and activation
 * 
 * Menu Items:
 * - Settings
 * - Refresh
 * - More time
 * - Sleep now
 */
class MainScreen : public Screen {
public:
    /**
     * Constructor
     * @param display Reference to M5GFX display
     * @param sessionManager Reference to the session manager
     * @param ui Reference to the UI class (for existing drawing methods)
     */
    MainScreen(M5GFX& display, UI& ui);
    
    /**
     * Set the screen manager (for navigation callbacks)
     * @param manager Pointer to screen manager
     */
    void setScreenManager(ScreenManager* manager);
    
    
    
    // ========================================================================
    // Screen Lifecycle
    // ========================================================================
    
    void onEnter() override;
    void onExit() override;
    void onResume() override;
    void update() override;
    void draw() override;
    
    // ========================================================================
    // Input Handling
    // ========================================================================
    
    void onButtonA() override;
    void onButtonB() override;
    void onButtonPower() override;
    void onButtonPowerHold() override;
    void onAppEvent(AppEvent event, const NetResult* result) override;
    
    // ========================================================================
    // Screen Metadata
    // ========================================================================
    
    const char* getTitle() const override { return "Screen Time"; }
    bool showsHeader() const override { return true; }
    bool needsFrequentUpdates() const override { return true; }
    bool hasMenu() const override { return true; }
    bool isMenuVisible() const override;
    
    // ========================================================================
    // Timer Control (exposed for external use)
    // ========================================================================
    
    /**
     * Start the timer
     * @return true if started successfully
     */
    bool startTimer();
    
    /**
     * Stop the timer
     * @param minimumDuration If > 0, enforce this as minimum session duration
     */
    void stopTimer(uint32_t minimumDuration = 0);
    
    /**
     * Toggle timer running state
     */
    void toggleTimer();
    
    /**
     * Check if timer is currently running
     * @return true if running
     */
    bool isTimerRunning() const;
    

    /**
     * Request more screen time
     * Submits request to API and starts polling for approval.
     */
    void requestMoreTime();
    
    
    /**
     * Show the "time is up" dialog
     * Used when timer expires, including on wake from sleep
     */
    void showTimeUpDialog();

private:
    M5GFX& _display;
    ScreenTimer& _timer;  // Owned by App
    UI& _ui;  // Reference to existing UI for drawing methods
    ScreenManager* _screenManager;
    
    // Owned menu - created in onEnter, destroyed in onExit
    DropdownMenu _menu;
    
    uint32_t _lastDisplayUpdateMs;
    
    // Menu setup and actions
    void setupMenu();
    void destroyMenu();
    
    // Menu action callbacks (static for use as function pointers)
    static void onMenuRefreshSync(int itemIndex, void* userData);
    static void onMenuRequestMoreTime(int itemIndex, void* userData);
    static void onMenuSleepNow(int itemIndex, void* userData);
    static void onMenuSettings(int itemIndex, void* userData);
    static void onMenuParent(int itemIndex, void* userData);
    
    // Menu action implementations
    void doRefreshSync();
    void doSleepNow();
    void doSettings();
    void doParent();
    
    // API integration
    
    
    
    
    // Drawing methods
    void drawFullScreen();
    void updateDynamicElements();
    void drawStatusBanner();
    
    // Timer expired handling
    
    // Dialog callback (static to be usable as function pointer)
    static void onTimeUpDialogResult(DialogResult result, void* userData);
    
    // Minimum session dialog callback
    static void onMinimumSessionDialogResult(DialogResult result, void* userData);
    
    // More-time polling callback
};

#endif // MAIN_SCREEN_H
