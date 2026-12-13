/**
 * select_child_screen.cpp - Select Child Screen implementation
 * 
 * @author Screen Time Tracker
 * @version 1.0
 */

#include <M5Unified.h>
#include <LittleFS.h>
#include "screens/select_child_screen.h"
#include "screen_manager.h"
#include "app.h"
#include "app_state.h"
#include "sound.h"
#include "config.h"
#include <Arduino.h>

// ============================================================================
// Constructor
// ============================================================================

SelectChildScreen::SelectChildScreen(M5GFX& display)
    : _display(display)
    , _screenManager(nullptr)
    , _memberCount(0)
    , _currentIndex(0)
    , _loading(false)
    , _loadFailed(false)
{
    memset(_members, 0, sizeof(_members));
    _familyId[0] = '\0';
}

void SelectChildScreen::setScreenManager(ScreenManager* manager) {
    _screenManager = manager;
}

// ============================================================================
// Screen Lifecycle
// ============================================================================

void SelectChildScreen::onEnter() {
    Serial.println("[SelectChildScreen] onEnter");
    requestMembers();
    draw();
}

void SelectChildScreen::requestMembers() {
    _currentIndex = 0;
    _memberCount = 0;
    _loading = true;
    _loadFailed = false;
    // Runs in the background. The answer arrives as AppEvent::FAMILY_LOADED.
    App::instance().sync().requestFamily();
}

void SelectChildScreen::onAppEvent(AppEvent event, const NetResult* result) {
    if (event == AppEvent::FAMILY_LOADED && result != nullptr) {
        _memberCount = result->memberCount > MAX_MEMBERS ? MAX_MEMBERS : result->memberCount;
        for (int i = 0; i < _memberCount; i++) {
            _members[i] = result->members[i];
        }
        strncpy(_familyId, result->familyId, sizeof(_familyId) - 1);
        _familyId[sizeof(_familyId) - 1] = '\0';
        _loading = false;
        _loadFailed = false;
        draw();
    } else if (event == AppEvent::FAMILY_FAILED) {
        _memberCount = 0;
        _loading = false;
        _loadFailed = true;
        draw();
    }
}

void SelectChildScreen::onExit() {
    Serial.println("[SelectChildScreen] onExit");
}

void SelectChildScreen::onResume() {
    Serial.println("[SelectChildScreen] onResume");
    draw();
}

void SelectChildScreen::update() {
    // No animation needed for this screen
}

void SelectChildScreen::draw() {
    _display.waitDisplay();
    _display.startWrite();
    
    drawBackground();
    drawTitle();
    
    if (_loading) {
        drawLoadingState();
    } else if (_memberCount > 0) {
        drawCurrentChild();
        if (_memberCount > 1) {
            drawChevrons();
        }
    } else {
        _display.setTextColor(COLOR_TEXT_SECONDARY);
        _display.setFont(&fonts::Font2);
        _display.setTextDatum(middle_center);
        if (_loadFailed) {
            _display.drawString("Could not load children", SCREEN_WIDTH / 2, SCREEN_HEIGHT / 2 - 10);
            _display.drawString("Press front button to retry", SCREEN_WIDTH / 2, SCREEN_HEIGHT / 2 + 12);
        } else {
            _display.drawString("No children found", SCREEN_WIDTH / 2, SCREEN_HEIGHT / 2);
        }
        _display.setTextDatum(top_left);
    }
    
    _display.endWrite();
    _display.display();
}

// ============================================================================
// Input Handling
// ============================================================================

void SelectChildScreen::onButtonA() {
    if (_memberCount > 0 && !_loading) {
        // Select current child
        Serial.printf("[SelectChildScreen] Selected: %s\n", _members[_currentIndex].name);
        playButtonBeep();
        confirmSelection();
    } else if (!_loading && _loadFailed) {
        playButtonBeep();
        requestMembers();
        draw();
    }
}

void SelectChildScreen::onButtonB() {
    if (_memberCount > 1 && !_loading) {
        // Next child
        selectNext();
        draw();
    }
}

void SelectChildScreen::onButtonPower() {
    if (_memberCount > 1 && !_loading) {
        // Previous child
        selectPrevious();
        draw();
    }
}

void SelectChildScreen::onButtonPowerHold() {
    Serial.println("[SelectChildScreen] Power hold - powering off");
    App::instance().powerOff();
}

// ============================================================================
// Drawing Methods
// ============================================================================

void SelectChildScreen::drawBackground() {
    _display.fillScreen(COLOR_BACKGROUND);
}

void SelectChildScreen::drawTitle() {
    _display.setTextColor(COLOR_TEXT_PRIMARY);
    _display.setFont(&fonts::Font2);
    _display.setTextSize(1);
    
    const char* title = getTitle();
    int textWidth = _display.textWidth(title);
    _display.setCursor((SCREEN_WIDTH - textWidth) / 2, TITLE_Y);
    _display.print(title);
}

void SelectChildScreen::drawCurrentChild() {
    if (_currentIndex < 0 || _currentIndex >= _memberCount) {
        return;
    }
    
    const NetFamilyMember& member = _members[_currentIndex];
    
    // NOTE: Draw name and dots BEFORE avatar because drawPng() affects
    // subsequent drawing operations. This order ensures all elements render.
    
    // Draw name below avatar area
    drawName(member.name);
    
    // Draw page indicator if multiple members
    if (_memberCount > 1) {
        int dotY = SCREEN_HEIGHT - 12;
        int totalWidth = _memberCount * 10 - 4;  // 6px dot + 4px spacing
        int startX = (SCREEN_WIDTH - totalWidth) / 2;
        
        for (int i = 0; i < _memberCount; i++) {
            uint16_t color = (i == _currentIndex) ? COLOR_ACCENT_PRIMARY : COLOR_TEXT_MUTED;
            int dotX = startX + i * 10;
            _display.fillCircle(dotX, dotY, 3, color);
        }
    }
    
    // Draw large avatar in center (last due to PNG rendering side effects)
    drawAvatar(member.initial, member.avatarName, SCREEN_WIDTH / 2, AVATAR_CENTER_Y, AVATAR_LARGE_RADIUS);
}

void SelectChildScreen::drawAvatar(char initial, const char* avatarName, int centerX, int centerY, int radius) {
    // Try to load and draw PNG avatar if avatarName is provided
    bool pngDrawn = false;
    
    if (avatarName != nullptr && avatarName[0] != '\0') {
        // Construct full path: /avatars/[avatarName]
        // Handle both cases: avatarName with or without .png extension
        char avatarPath[64];
        
        // Check if avatarName already ends with .png
        size_t len = strlen(avatarName);
        bool hasPngExtension = (len > 4 && strcmp(&avatarName[len - 4], ".png") == 0);
        
        if (hasPngExtension) {
            // Already has extension, use as-is
            snprintf(avatarPath, sizeof(avatarPath), "/avatars/%s", avatarName);
        } else {
            // No extension, append .png
            snprintf(avatarPath, sizeof(avatarPath), "/avatars/%s.png", avatarName);
        }
        
        // Try to load PNG from LittleFS
        if (LittleFS.exists(avatarPath)) {
            // Draw background circle first (in case PNG has transparency)
            _display.fillCircle(centerX, centerY, radius, COLOR_AVATAR_PRIMARY);
            
            // Load and draw PNG centered in the circle
            File avatarFile = LittleFS.open(avatarPath, "r");
            if (avatarFile) {
                // Calculate top-left position to center the image in the circle
                // PNG is 50x50, avatar diameter is 50 (radius 25), so no scaling needed
                int imgX = centerX - radius;
                int imgY = centerY - radius;
                
                // Draw PNG at position
                _display.drawPng(&avatarFile, imgX, imgY);
                
                avatarFile.close();
                pngDrawn = true;
                
                // Draw border after PNG
                _display.drawCircle(centerX, centerY, radius, COLOR_AVATAR_BORDER);
                _display.drawCircle(centerX, centerY, radius + 1, COLOR_AVATAR_BORDER);
            }
        }
    }
    
    // Fallback: Draw initial letter if PNG not available
    if (!pngDrawn) {
        // Draw circular avatar with primary color
        _display.fillCircle(centerX, centerY, radius, COLOR_AVATAR_PRIMARY);
        
        // Draw border
        _display.drawCircle(centerX, centerY, radius, COLOR_AVATAR_BORDER);
        _display.drawCircle(centerX, centerY, radius + 1, COLOR_AVATAR_BORDER);
        
        // Draw initial centered in circle
        _display.setTextColor(COLOR_TEXT_PRIMARY);
        _display.setFont(&fonts::Font4);  // Larger font for bigger avatar
        _display.setTextSize(1);
        
        char initialStr[2] = {initial, '\0'};
        int textWidth = _display.textWidth(initialStr);
        int textX = centerX - textWidth / 2;
        int textY = centerY - 12;  // Approximate vertical center for Font4
        
        _display.setCursor(textX, textY);
        _display.print(initialStr);
    }
}

void SelectChildScreen::drawName(const char* name) {
    // Set text properties
    _display.setTextDatum(textdatum_t::top_center);
    _display.setTextColor(COLOR_TEXT_PRIMARY, COLOR_BACKGROUND);
    _display.setFont(&fonts::Font2);
    _display.setTextSize(1);
    
    // Draw name centered
    _display.drawString(name, SCREEN_WIDTH / 2, NAME_Y);
}

void SelectChildScreen::drawChevrons() {
    // Left chevron (previous)
    drawChevronLeft(CHEVRON_LEFT_X, CHEVRON_Y);
    
    // Right chevron (next)
    drawChevronRight(CHEVRON_RIGHT_X, CHEVRON_Y);
}

void SelectChildScreen::drawChevronLeft(int x, int y) {
    // Draw < shape
    int size = 10;
    uint16_t color = COLOR_TEXT_SECONDARY;
    
    // Draw lines for chevron
    _display.drawLine(x + size, y - size, x, y, color);
    _display.drawLine(x, y, x + size, y + size, color);
    
    // Make it thicker
    _display.drawLine(x + size, y - size + 1, x, y + 1, color);
    _display.drawLine(x, y + 1, x + size, y + size + 1, color);
}

void SelectChildScreen::drawChevronRight(int x, int y) {
    // Draw > shape
    int size = 10;
    uint16_t color = COLOR_TEXT_SECONDARY;
    
    // Draw lines for chevron
    _display.drawLine(x - size, y - size, x, y, color);
    _display.drawLine(x, y, x - size, y + size, color);
    
    // Make it thicker
    _display.drawLine(x - size, y - size + 1, x, y + 1, color);
    _display.drawLine(x, y + 1, x - size, y + size + 1, color);
}

void SelectChildScreen::drawLoadingState() {
    _display.setTextColor(COLOR_TEXT_SECONDARY);
    _display.setFont(&fonts::Font2);
    _display.setTextSize(1);
    
    const char* msg = "Loading...";
    int textWidth = _display.textWidth(msg);
    _display.setCursor((SCREEN_WIDTH - textWidth) / 2, SCREEN_HEIGHT / 2 - 8);
    _display.print(msg);
}

// ============================================================================
// Navigation
// ============================================================================

void SelectChildScreen::selectNext() {
    if (_memberCount <= 1) return;
    
    _currentIndex = (_currentIndex + 1) % _memberCount;
    Serial.printf("[SelectChildScreen] Next: %d (%s)\n", 
                  _currentIndex, _members[_currentIndex].name);
}

void SelectChildScreen::selectPrevious() {
    if (_memberCount <= 1) return;
    
    _currentIndex = (_currentIndex - 1 + _memberCount) % _memberCount;
    Serial.printf("[SelectChildScreen] Previous: %d (%s)\n", 
                  _currentIndex, _members[_currentIndex].name);
}

void SelectChildScreen::confirmSelection() {
    if (_currentIndex < 0 || _currentIndex >= _memberCount) {
        return;
    }

    const NetFamilyMember& member = _members[_currentIndex];
    Serial.printf("[SelectChildScreen] Confirmed selection: %s (%s)\n", member.name, member.id);

    App::instance().selectChild(member, _familyId);

    if (_screenManager != nullptr) {
        _screenManager->navigateTo(ScreenType::MAIN);
    }
}
