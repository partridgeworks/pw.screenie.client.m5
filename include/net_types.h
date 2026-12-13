/**
 * net_types.h - Messages exchanged between the main loop and the network task.
 *
 * Both structs are plain data and are copied through FreeRTOS queues. The
 * network task receives everything it needs in the request (including the
 * API key) and reports everything it learned in the result. It never reads
 * or writes application state.
 */
#ifndef NET_TYPES_H
#define NET_TYPES_H

#include <stdint.h>

enum class NetJob : uint8_t {
    NONE = 0,
    SYNC_CLOCK,        // NTP, falling back to the server's HTTP Date header
    FETCH_ALLOWANCE,   // Today's effective allowance
    FETCH_SCHEDULE,    // Weekly base schedule (offline fallback)
    PUSH_SESSION,      // Report a session: in progress (sessionActive) or finished
    REQUEST_GRANT,     // Ask for more time
    POLL_GRANT,        // Check an earlier request for more time
    PAIR_INIT,         // Get a pairing code
    PAIR_POLL,         // Check whether pairing completed
    FETCH_FAMILY       // Family id and members
};

enum class NetError : uint8_t {
    OK = 0,
    WIFI_NOT_CONFIGURED,
    NO_WIFI,           // Could not join the WiFi network
    TRANSPORT,         // Joined WiFi but the request did not complete
    AUTH,              // HTTP 401 or 403: the API key is not accepted
    CLIENT,            // Other HTTP 4xx: the server rejected this request
    SERVER,            // HTTP 5xx
    PARSE              // Response was not what was expected
};

struct NetRequest {
    NetJob   job;
    uint32_t seq;               // Echoed in the result

    char     apiKey[64];
    char     familyId[32];
    char     childId[32];
    char     childName[24];
    char     date[12];          // "YYYY-MM-DD" for FETCH_ALLOWANCE and REQUEST_GRANT
    char     id[32];            // Grant id or pairing code
    int64_t  sessionStart;      // PUSH_SESSION
    uint32_t durationMinutes;   // PUSH_SESSION
    bool     sessionActive;     // PUSH_SESSION: true = still running, false = finished
    uint32_t bonusMinutes;      // REQUEST_GRANT
};

constexpr int NET_MAX_MEMBERS = 8;

struct NetFamilyMember {
    char id[32];
    char name[32];
    char avatarName[32];
    char initial;
};

struct NetResult {
    NetJob   job;
    uint32_t seq;
    NetError error;
    int16_t  httpCode;          // 0 when no HTTP response was received

    int64_t  ntpTime;           // SYNC_CLOCK: UTC epoch from NTP, 0 if NTP failed
    int64_t  serverTime;        // UTC epoch from the HTTP Date header, 0 if absent

    // FETCH_ALLOWANCE
    uint32_t allowanceMinutes;
    bool     unlimited;

    // FETCH_SCHEDULE: minutes per weekday, index 0 = Sunday (see day_state.h markers)
    int16_t  weekMinutes[7];

    // REQUEST_GRANT / POLL_GRANT / PAIR_INIT (id = grant id or pairing code)
    char     id[32];
    bool     pending;
    bool     granted;
    bool     denied;
    bool     expired;
    uint32_t bonusMinutes;

    // PAIR_POLL
    char     apiKey[64];
    char     username[32];

    // FETCH_FAMILY (children only)
    char     familyId[32];
    uint8_t  memberCount;
    NetFamilyMember members[NET_MAX_MEMBERS];
};

#endif // NET_TYPES_H
