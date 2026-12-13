/**
 * sync_service.h - Decides what network work to do next, and applies the results.
 *
 * Everything the device needs from the network is expressed here as a want
 * (sync the clock, fetch today's allowance, announce a session in progress,
 * upload a finished session, poll a request). SyncService submits one job at a time to the network task,
 * retries failures with a backoff, and reports outcomes as events. A failure
 * never blocks the user interface: the want simply stays outstanding.
 *
 * Main loop only.
 */
#ifndef SYNC_SERVICE_H
#define SYNC_SERVICE_H

#include <stdint.h>
#include "net_types.h"
#include "net_worker.h"
#include "power_policy.h"

class ClockService;
class DayManager;
struct Outbox;

enum class SyncEvent : uint8_t {
    CLOCK_SYNCED,        // The clock was set from the network
    CLOCK_FAILED,
    ALLOWANCE_UPDATED,   // Today's allowance came from the server
    ALLOWANCE_FAILED,
    AUTH_FAILED,         // The server rejected the API key
    REFRESH_DONE,        // A user-requested refresh finished
    REFRESH_FAILED,
    GRANT_SENT,          // "More time" request accepted by the server
    GRANT_SEND_FAILED,
    GRANT_GRANTED,
    GRANT_DENIED,
    PAIR_CODE,           // result.id holds the pairing code
    PAIR_FAILED,
    PAIR_EXPIRED,
    PAIR_SUCCESS,        // result.apiKey / result.username are set
    FAMILY_LOADED,       // result.familyId / result.members are set
    FAMILY_FAILED
};

class SyncListener {
public:
    virtual ~SyncListener() = default;
    virtual void onSyncEvent(SyncEvent event, const NetResult& result) = 0;
};

class SyncService {
public:
    SyncService(ClockService& clock, DayManager& day, Outbox& outbox);

    /** Start the network task. */
    bool begin(SyncListener* listener);

    /** Collect a finished result and start the next job. Call every loop. */
    void tick(uint32_t nowMs);

    // ---- Background wants ----
    void wantAllowance() { _wantAllowance = true; }
    void wantSchedule() { _wantSchedule = true; }

    // ---- User-initiated ----
    /** Sync clock and allowance now. Reports REFRESH_DONE or REFRESH_FAILED. */
    void userRefresh();
    /** Ask for more time. Reports GRANT_SENT or GRANT_SEND_FAILED. */
    void requestMoreTime();
    /** Get a pairing code and poll until paired, expired or stopped. */
    void startPairing();
    void stopPairing();
    /** Load the family's children. Reports FAMILY_LOADED or FAMILY_FAILED. */
    void requestFamily();

    // ---- State ----
    bool isBusy() const { return _worker.isBusy(); }
    bool isPairing() const { return _pairInitWanted || _pairCode[0] != '\0'; }
    /** True while an answer to a "more time" request is being polled for actively. */
    bool isGrantPollActive() const;
    bool authFailed() const { return _authFailed; }
    void clearAuthFailed() { _authFailed = false; }
    NetworkStatus wifiStatus() const { return _worker.wifiStatus(); }

    /** True once if the outbox changed and should be saved. */
    bool takeOutboxDirty();

private:
    ClockService& _clock;
    DayManager& _day;
    Outbox& _outbox;
    NetWorker _worker;
    SyncListener* _listener;
    NetRequest _request;
    NetResult _result;
    uint32_t _seq;

    Backoff _backoff;
    bool _wantAllowance;
    bool _wantSchedule;
    bool _refreshPending;
    bool _clockGaveUp;        // Routine sync failed with a trusted clock: stop trying this wake
    bool _authFailed;
    bool _outboxDirty;

    int64_t _announceInFlight;  // Start time of the session being announced, 0 = none

    bool _grantRequestWanted;
    uint32_t _grantLastPollMs;
    bool _grantPolledThisWake;

    bool _pairInitWanted;
    char _pairCode[32];
    uint32_t _pairStartMs;
    uint32_t _pairLastPollMs;

    bool _familyWanted;

    bool pickNext(uint32_t nowMs);
    void prepare(NetJob job);
    void handle(uint32_t nowMs);
    void emit(SyncEvent event);
    void finishRefresh(bool ok);
    void noteFailure(uint32_t nowMs);
};

#endif // SYNC_SERVICE_H
