/**
 * select_child_screen.h - Select Child Screen for Screen Time Tracker
 * 
 * Displays a paged list of family members (children) for selection.
 * Shows one child at a time with avatar and name, with chevron arrows
 * indicating pagination.
 * 
 * @author Screen Time Tracker
 * @version 1.0
 */

#ifndef SELECT_CHILD_SCREEN_H
#define SELECT_CHILD_SCREEN_H

#include "../screen.h"
#include "../app_state.h"
#include "../net_types.h"  // For NetFamilyMember
#include <M5GFX.h>

// Forward declarations
class ScreenManager;


/**
 * SelectChildScreen - Family member selection screen
 * 
 * Shows:
 * - Title "Select child"
 * - Large avatar circle with initial
 * - Child name below avatar
 * - Left/right chevron arrows for pagination
 * 
 * Button Mapping:
 * - Button A: Select the displayed child
 * - Button B: Next child (cycle through)
 * - Power click: Previous child
 * - Power hold: Power off
 */
class SelectChildScreen : public Screen {
public:
    /**
     * Constructor
     * @param display Reference to M5GFX display
     */
    explicit SelectChildScreen(M5GFX& display);
    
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
    
    const char* getTitle() const override { return "Select child"; }
    bool showsHeader() const override { return false; }  // Custom full-screen layout
    bool needsFrequentUpdates() const override { return false; }
    
private:
    M5GFX& _display;
    ScreenManager* _screenManager;
    
    // Family members list
    static constexpr int MAX_MEMBERS = NET_MAX_MEMBERS;
    NetFamilyMember _members[MAX_MEMBERS];
    char _familyId[32];
    bool _loadFailed;
    int _memberCount;
    int _currentIndex;
    
    // Loading state
    bool _loading;
    
    // Layout constants
    static constexpr int TITLE_Y = 12;
    static constexpr int AVATAR_CENTER_Y = 65;
    static constexpr int AVATAR_LARGE_RADIUS = 25;
    static constexpr int NAME_Y = 105;  // Below avatar (65 + 25 radius + 15 spacing)
    static constexpr int CHEVRON_Y = 65;
    static constexpr int CHEVRON_LEFT_X = 20;
    static constexpr int CHEVRON_RIGHT_X = 220;
    
    // Drawing methods
    void drawBackground();
    void drawTitle();
    void drawCurrentChild();
    void drawAvatar(char initial, const char* avatarName, int centerX, int centerY, int radius);
    void drawName(const char* name);
    void drawChevrons();
    void drawChevronLeft(int x, int y);
    void drawChevronRight(int x, int y);
    void drawLoadingState();
    
    // Navigation
    void selectNext();
    void selectPrevious();
    void confirmSelection();
    void requestMembers();
};

#endif // SELECT_CHILD_SCREEN_H
