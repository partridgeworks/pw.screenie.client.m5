/**
 * persistence.h - Data Persistence for Screen Time Tracker
 * 
 * Handles saving/loading of session data and application state
 * using ESP32 NVS (Non-Volatile Storage) via the Preferences library.
 * 
 * NVS is preferred over SD card for this use case because:
 * - M5StickC-Plus 2 doesn't have an SD card slot
 * - NVS is built into ESP32 flash with wear leveling
 * - Ideal for small key-value data (session tokens, settings)
 * - No external hardware required
 * 
 * @author Screen Time Tracker
 * @version 1.0
 */

#ifndef PERSISTENCE_H
#define PERSISTENCE_H

#include <stdint.h>
#include <Preferences.h>

// Forward declarations
struct UserSession;
struct DayRecord;
struct Outbox;

// ============================================================================
// NVS Namespace and Keys
// ============================================================================

// NVS namespace (max 15 chars)
constexpr const char* NVS_NAMESPACE = "screentimer";

// NVS Keys (max 15 chars each)
constexpr const char* KEY_IS_LOGGED_IN      = "isLoggedIn";
constexpr const char* KEY_API_KEY           = "apiKey";
constexpr const char* KEY_FAMILY_ID         = "familyId";
constexpr const char* KEY_USERNAME          = "username";
constexpr const char* KEY_CHILD_ID          = "childId";
constexpr const char* KEY_CHILD_NAME        = "childName";
constexpr const char* KEY_CHILD_INITIAL     = "childInitial";
constexpr const char* KEY_CHILD_AVATAR      = "childAvatar";   // Avatar filename with extension (e.g., "1F3B1_color.png")
constexpr const char* KEY_DATA_VERSION      = "dataVersion";
constexpr const char* KEY_DAY_RECORD        = "dayRecord";     // Single record of today (see day_state.h)
constexpr const char* KEY_OUTBOX            = "outbox";        // Sessions awaiting upload (see outbox.h)
constexpr const char* KEY_BRIGHTNESS_LEVEL  = "brightness";    // Brightness level (1-4)

// Data version for migration support
constexpr uint8_t PERSISTENCE_DATA_VERSION = 2;  // Bumped for consumed time model

// ============================================================================
// PersistenceManager Class
// ============================================================================

/**
 * PersistenceManager - Handles saving/loading data to ESP32 NVS
 * 
 * Uses the ESP32 Preferences library for persistent key-value storage.
 * All data is stored in a single namespace "screentimer".
 * 
 * Usage:
 *   PersistenceManager& persistence = PersistenceManager::getInstance();
 *   persistence.begin();
 *   
 *   // Load session on startup
 *   UserSession session;
 *   if (persistence.loadSession(session)) { ... }
 *   
 *   // Save session after login
 *   persistence.saveSession(session);
 */
class PersistenceManager {
public:
    /**
     * Get the singleton instance
     * @return Reference to the PersistenceManager instance
     */
    static PersistenceManager& getInstance();
    
    // Prevent copying
    PersistenceManager(const PersistenceManager&) = delete;
    PersistenceManager& operator=(const PersistenceManager&) = delete;
    
    // ========================================================================
    // Initialization
    // ========================================================================
    
    /**
     * Initialize the persistence manager
     * Must be called before any other methods.
     * @return true if initialization successful
     */
    bool begin();
    
    /**
     * Check if persistence is initialized
     * @return true if begin() was called successfully
     */
    bool isInitialized() const;
    
    // ========================================================================
    // Session Persistence (R8.1)
    // ========================================================================
    
    /**
     * Save user session to NVS
     * Stores API key, username, and selected child info.
     * @param session The session data to save
     * @return true if save successful
     */
    bool saveSession(const UserSession& session);
    
    /**
     * Load user session from NVS
     * Populates session struct with stored data.
     * @param session Output parameter for loaded session
     * @return true if session was loaded (user was logged in), false if no session
     */
    bool loadSession(UserSession& session);
    
    /**
     * Clear stored session (logout)
     * Removes all session-related data from NVS.
     * @return true if clear successful
     */
    bool clearSession();
    
    /**
     * Check if a session exists in storage
     * @return true if user was previously logged in
     */
    bool hasStoredSession();
    
    // ========================================================================
    // Day Record and Session Outbox
    // ========================================================================
    
    /** Save the single record that describes today (see day_state.h). */
    bool saveDayRecord(const DayRecord& record);
    
    /** @return false if nothing usable is stored */
    bool loadDayRecord(DayRecord& record);
    
    /** Save the sessions waiting to be uploaded (see outbox.h). */
    bool saveOutbox(const Outbox& outbox);
    
    /** @return false if nothing usable is stored */
    bool loadOutbox(Outbox& outbox);
    
    // ========================================================================
    // Clock Sync Time
    // ========================================================================
    
    /** Save the UTC epoch of the last successful network time sync. */
    bool saveLastNtpSyncTime(int64_t timestamp);
    
    /** @return UTC epoch of the last network time sync, or 0 if never synced */
    int64_t getLastNtpSyncTime();

    
    // ========================================================================
    // Brightness Persistence
    // ========================================================================
    
    /**
     * Save brightness level (1-4)
     * @param level Brightness level (1=Dim, 2=Normal, 3=Bright, 4=Very Bright)
     * @return true if save successful
     */
    bool saveBrightnessLevel(uint8_t level);
    
    /**
     * Load brightness level
     * @return Brightness level (1-4), or 0 if not set
     */
    uint8_t loadBrightnessLevel();
    
    // ========================================================================
    // Utility
    // ========================================================================
    
    /**
     * Clear all stored data
     * Use for factory reset or testing.
     * @return true if clear successful
     */
    bool clearAll();
    
    /**
     * Get stored data version
     * Used for data migration on app updates.
     * @return Data version number, or 0 if not set
     */
    uint8_t getDataVersion();
    
    /**
     * Print stored data to Serial (for debugging)
     */
    void debugPrint();

private:
    /**
     * Private constructor for singleton
     */
    PersistenceManager();
    
    /**
     * Destructor - closes NVS
     */
    ~PersistenceManager();
    
    /**
     * Open NVS namespace for reading/writing
     * @param readOnly true for read-only access
     * @return true if opened successfully
     */
    bool openNamespace(bool readOnly);
    
    /**
     * Close NVS namespace
     */
    void closeNamespace();
    
    /**
     * Migrate data from older versions if needed
     */
    void migrateDataIfNeeded();
    bool saveBlob(const char* key, const void* data, size_t size);
    bool loadBlob(const char* key, void* data, size_t size);
    
    Preferences _prefs;
    bool _initialized;
    bool _namespaceOpen;
};

#endif // PERSISTENCE_H
