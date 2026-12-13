/**
 * app_state.h - Application State for Screen Time Tracker
 * 
 * Centralized state management using singleton pattern.
 * Holds user session, screen time data, and network status.
 * 
 * @author Screen Time Tracker
 * @version 1.0
 */

#ifndef APP_STATE_H
#define APP_STATE_H

#include <stdint.h>
#include "config.h"
#include "network.h"
#include "screen_manager.h"

// Forward declaration
class PersistenceManager;

// ============================================================================
// Data Structures
// ============================================================================

/**
 * UserSession - Logged-in user information
 */
struct UserSession {
    bool isLoggedIn;                     // Whether user is authenticated
    char apiKey[64];                     // API key from authentication
    char familyId[32];                   // Family group ID (for API calls)
    char username[MAX_NAME_LENGTH];      // Display name
    char selectedChildId[32];            // ID of selected child/family member
    char selectedChildName[MAX_NAME_LENGTH]; // Name of selected child
    char selectedChildInitial;           // Initial letter for avatar
    char selectedChildAvatarName[32];    // Avatar filename with extension (e.g., "1F3B1_color.png")
    
    UserSession() 
        : isLoggedIn(false)
        , selectedChildInitial(DEFAULT_USER_INITIAL)
    {
        apiKey[0] = '\0';
        familyId[0] = '\0';
        username[0] = '\0';
        selectedChildId[0] = '\0';
        selectedChildName[0] = '\0';
        selectedChildAvatarName[0] = '\0';
    }
};


// ============================================================================
// AppState Singleton
// ============================================================================

/**
 * AppState - Centralized application state (singleton)
 * 
 * Access via AppState::getInstance()
 */
class AppState {
public:
    /**
     * Get the singleton instance
     * @return Reference to the AppState instance
     */
    static AppState& getInstance();
    
    // Prevent copying
    AppState(const AppState&) = delete;
    AppState& operator=(const AppState&) = delete;
    
    // ========================================================================
    // User Session
    // ========================================================================
    
    /**
     * Get the current user session
     * @return Reference to user session data
     */
    UserSession& getSession();
    const UserSession& getSession() const;
    
    /**
     * Check if user is logged in
     * @return true if logged in with valid API key
     */
    bool isLoggedIn() const;
    
    /**
     * Check if a child/family member is selected
     * @return true if a child is selected
     */
    bool hasSelectedChild() const;
    
    /**
     * Get the display initial for the avatar
     * Uses selected child initial, or default if none selected
     * @return Character to display in avatar
     */
    char getAvatarInitial() const;
    
    /**
     * Get the display name
     * Uses selected child name, or default if none selected
     * @return Name string
     */
    const char* getDisplayName() const;
    
    // ========================================================================
    // Network Status
    // ========================================================================
    
    /**
     * Get current network status
     * @return Current network status
     */
    NetworkStatus getNetworkStatus() const;
    
    /**
     * Update network status
     * @param status New status
     */
    void setNetworkStatus(NetworkStatus status);
    
    // ========================================================================
    // Screen Flow
    // ========================================================================
    
    /**
     * Determine which screen should be shown initially
     * Based on login state and child selection
     * @return Initial screen type
     */
    ScreenType determineInitialScreen() const;
    
    // ========================================================================
    // Persistence (R8)
    // ========================================================================
    
    /**
     * Load state from persistent storage
     * Call this once during app startup, after PersistenceManager::begin()
     * @return true if session was restored (user was logged in)
     */
    bool loadFromPersistence();
    
    /**
     * Save session to persistent storage
     * Call this after login or child selection changes
     * @return true if save successful
     */
    bool saveSessionToPersistence();
    
    /**
     * Clear all persistent data (logout)
     * Clears session and resets state to defaults
     * @return true if clear successful
     */
    bool clearPersistence();

private:
    /**
     * Private constructor for singleton
     */
    AppState();
    
    UserSession _session;
    NetworkStatus _networkStatus;
};

#endif // APP_STATE_H
