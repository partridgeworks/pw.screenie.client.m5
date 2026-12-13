/**
 * app_state.cpp - Application State implementation
 * 
 * @author Screen Time Tracker
 * @version 1.0
 */

#include "app_state.h"
#include "persistence.h"
#include <time.h>
#include <Arduino.h>

// ============================================================================
// Singleton Instance
// ============================================================================

AppState& AppState::getInstance() {
    static AppState instance;
    return instance;
}

// ============================================================================
// Constructor
// ============================================================================

AppState::AppState()
    : _session()
    , _networkStatus(NetworkStatus::DISCONNECTED)
{
    // Initialize with default user name
    strncpy(_session.username, DEFAULT_USER_NAME, MAX_NAME_LENGTH - 1);
    _session.username[MAX_NAME_LENGTH - 1] = '\0';
    _session.selectedChildInitial = DEFAULT_USER_INITIAL;
}

// ============================================================================
// User Session
// ============================================================================

UserSession& AppState::getSession() {
    return _session;
}

const UserSession& AppState::getSession() const {
    return _session;
}

bool AppState::isLoggedIn() const {
    return _session.isLoggedIn && _session.apiKey[0] != '\0';
}

bool AppState::hasSelectedChild() const {
    return _session.selectedChildId[0] != '\0';
}

char AppState::getAvatarInitial() const {
    if (hasSelectedChild() && _session.selectedChildInitial != '\0') {
        return _session.selectedChildInitial;
    }
    return DEFAULT_USER_INITIAL;
}

const char* AppState::getDisplayName() const {
    if (hasSelectedChild() && _session.selectedChildName[0] != '\0') {
        return _session.selectedChildName;
    }
    if (_session.username[0] != '\0') {
        return _session.username;
    }
    return DEFAULT_USER_NAME;
}



// ============================================================================
// Network Status
// ============================================================================

NetworkStatus AppState::getNetworkStatus() const {
    return _networkStatus;
}

void AppState::setNetworkStatus(NetworkStatus status) {
    _networkStatus = status;
}




// ============================================================================
// Screen Flow
// ============================================================================

ScreenType AppState::determineInitialScreen() const {
    // Check login state and navigate accordingly (per Phase 4)
    if (!isLoggedIn()) {
        Serial.println("[AppState] Not logged in -> LOGIN screen");
        return ScreenType::LOGIN;
    }
    
    if (!hasSelectedChild()) {
        Serial.println("[AppState] No child selected -> SELECT_CHILD screen");
        return ScreenType::SELECT_CHILD;
    }
    
    Serial.println("[AppState] Logged in with child -> MAIN screen");
    return ScreenType::MAIN;
}

// ============================================================================
// Persistence (R8)
// ============================================================================

bool AppState::loadFromPersistence() {
    PersistenceManager& persistence = PersistenceManager::getInstance();
    
    Serial.println("[AppState] Loading state from persistence...");
    
    // Load session data
    bool hadSession = persistence.loadSession(_session);
    
    if (hadSession) {
        Serial.printf("[AppState] Session restored (user: %s, child: %s)\n",
                      _session.username,
                      _session.selectedChildName[0] ? _session.selectedChildName : "none");
    } else {
        Serial.println("[AppState] No stored session (first run or logged out)");
    }
    
    return hadSession;
}

bool AppState::saveSessionToPersistence() {
    PersistenceManager& persistence = PersistenceManager::getInstance();
    
    bool success = persistence.saveSession(_session);
    
    if (success) {
        Serial.println("[AppState] Session saved to persistence");
    } else {
        Serial.println("[AppState] ERROR: Failed to save session");
    }
    
    return success;
}



bool AppState::clearPersistence() {
    PersistenceManager& persistence = PersistenceManager::getInstance();
    
    Serial.println("[AppState] Clearing persistence and resetting state...");
    
    // Clear persistent storage
    bool success = persistence.clearSession();
    
    // Reset session to defaults
    _session = UserSession();
    strncpy(_session.username, DEFAULT_USER_NAME, MAX_NAME_LENGTH - 1);
    _session.username[MAX_NAME_LENGTH - 1] = '\0';
    _session.selectedChildInitial = DEFAULT_USER_INITIAL;
    
    if (success) {
        Serial.println("[AppState] Persistence cleared and state reset");
    } else {
        Serial.println("[AppState] ERROR: Failed to clear persistence");
    }
    
    return success;
}
