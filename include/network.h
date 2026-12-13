/**
 * network.h - WiFi link management.
 *
 * WifiLink is used only from the network task (see net_worker.h). It joins
 * the network on demand and drops it again after a period without use. All
 * calls block, which is why they are kept off the main loop.
 */
#ifndef NETWORK_H
#define NETWORK_H

#include <stdint.h>
#include <time.h>
#include "config.h"

/**
 * NetworkStatus - Connection state, as shown by the header icon.
 */
enum class NetworkStatus : uint8_t {
    DISCONNECTED,
    CONNECTING,
    CONNECTED,
    ERROR
};

class WifiLink {
public:
    WifiLink();

    /** Join WiFi if not already joined. Blocks for up to WIFI_CONNECT_TIMEOUT_MS. */
    bool ensureConnected();

    /** Drop the link if it has been idle for longer than WIFI_KEEPALIVE_MS. */
    void disconnectIfIdle();

    /** Drop the link now. */
    void disconnect();

    bool isConnected() const;

    /** Safe to read from any task. */
    NetworkStatus status() const { return _status; }

    /**
     * Get the time from NTP. Requires a connection. Blocks for up to
     * NTP_SYNC_TIMEOUT_MS. Sets the system clock as a side effect.
     * @return UTC epoch seconds, or 0 on failure
     */
    time_t ntpTime();

private:
    volatile NetworkStatus _status;
    uint32_t _lastUseMs;
};

#endif // NETWORK_H
