/**
 * api_client.h - REST client for the Screenie server.
 *
 * Runs only on the network task. Each call is described by a NetRequest and
 * answered with a NetResult (see net_types.h). The client keeps no session
 * state: the API key and ids arrive with every request.
 */
#ifndef API_CLIENT_H
#define API_CLIENT_H

#include <stdint.h>
#include <stddef.h>
#include "config.h"
#include "net_types.h"

class WifiLink;
class WiFiClientSecure;

class ApiClient {
public:
    ApiClient();

    void begin(WifiLink& wifi, const char* baseUrl = API_BASE_URL);

    /** Carry out one request. Blocks. Always fills in result.error. */
    void execute(const NetRequest& request, NetResult& result);

private:
    WifiLink* _wifi;
    char _baseUrl[128];
    WiFiClientSecure* _secureClient;
    char* _responseBuffer;

    /**
     * @param body nullptr for GET, otherwise the POST body (may be "")
     * @return HTTP status, or a negative value if no response was received
     */
    int http(const char* endpoint, const char* body, const char* apiKey, NetResult& result);

    /** Classify an HTTP status into result.error. @return true for 2xx */
    static bool classify(int httpCode, NetResult& result);

    void syncClock(NetResult& result);
    void fetchAllowance(const NetRequest& request, NetResult& result);
    void fetchSchedule(const NetRequest& request, NetResult& result);
    void pushSession(const NetRequest& request, NetResult& result);
    void requestGrant(const NetRequest& request, NetResult& result);
    void pollGrant(const NetRequest& request, NetResult& result);
    void pairInit(NetResult& result);
    void pairPoll(const NetRequest& request, NetResult& result);
    void fetchFamily(const NetRequest& request, NetResult& result);
};

#endif // API_CLIENT_H
