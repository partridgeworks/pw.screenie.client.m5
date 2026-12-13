/**
 * api_client.cpp - REST client for the Screenie server (runs on the network task).
 */
#include "api_client.h"

#include <Arduino.h>
#include <HTTPClient.h>
#include <ArduinoJson.h>
#include <WiFiClientSecure.h>
#include <string.h>
#include <time.h>

#include "network.h"
#include "core_time.h"
#include "day_state.h"

static constexpr uint32_t HTTP_TIMEOUT_MS = 10000;
static constexpr size_t RESPONSE_BUFFER_SIZE = 8192;

static constexpr const char* ENDPOINT_DEVICE_CODE = "pairing/devicecode";
static constexpr const char* ENDPOINT_FAMILY = "family/default";
static constexpr const char* ENDPOINT_TIME_PROBE = "me";
static constexpr const char* ENDPOINT_SCREENTIME = "family/%s/child/%s/screentime/on-date/%s";
static constexpr const char* ENDPOINT_SCHEDULE = "family/%s/child/%s/screentime/allowances";
static constexpr const char* ENDPOINT_SESSION = "family/%s/child/%s/session";
static constexpr const char* ENDPOINT_GRANT = "family/%s/child/%s/grant";
static constexpr const char* ENDPOINT_GRANT_STATUS = "grant/%s";

static void copyText(char* destination, size_t size, const char* source) {
    strncpy(destination, source ? source : "", size - 1);
    destination[size - 1] = '\0';
}

ApiClient::ApiClient()
    : _wifi(nullptr)
    , _secureClient(nullptr)
    , _responseBuffer(nullptr)
{
    _baseUrl[0] = '\0';
}

void ApiClient::begin(WifiLink& wifi, const char* baseUrl) {
    _wifi = &wifi;
    copyText(_baseUrl, sizeof(_baseUrl), baseUrl);

    // Heap allocated: the TLS client and response buffer are too large for a task stack.
    if (_secureClient == nullptr) {
        _secureClient = new WiFiClientSecure();
        // NOTE: certificate verification is disabled, as it was before this
        // rewrite. Enabling it needs a CA bundle or pinned root certificate.
        _secureClient->setInsecure();
    }
    if (_responseBuffer == nullptr) {
        _responseBuffer = new char[RESPONSE_BUFFER_SIZE];
    }

    Serial.printf("[Api] Base URL: %s\n", _baseUrl);
}

// ============================================================================
// Dispatch
// ============================================================================

void ApiClient::execute(const NetRequest& request, NetResult& result) {
    memset(&result, 0, sizeof(result));
    result.job = request.job;
    result.seq = request.seq;
    result.error = NetError::TRANSPORT;
    for (int i = 0; i < 7; i++) {
        result.weekMinutes[i] = WEEK_MINUTES_UNKNOWN;
    }

    if (_wifi == nullptr || _secureClient == nullptr || _responseBuffer == nullptr) {
        return;
    }

    if (!isWifiConfigured()) {
        result.error = NetError::WIFI_NOT_CONFIGURED;
        return;
    }
    if (!_wifi->ensureConnected()) {
        result.error = NetError::NO_WIFI;
        return;
    }

    switch (request.job) {
        case NetJob::SYNC_CLOCK:      syncClock(result); break;
        case NetJob::FETCH_ALLOWANCE: fetchAllowance(request, result); break;
        case NetJob::FETCH_SCHEDULE:  fetchSchedule(request, result); break;
        case NetJob::PUSH_SESSION:    pushSession(request, result); break;
        case NetJob::REQUEST_GRANT:   requestGrant(request, result); break;
        case NetJob::POLL_GRANT:      pollGrant(request, result); break;
        case NetJob::PAIR_INIT:       pairInit(result); break;
        case NetJob::PAIR_POLL:       pairPoll(request, result); break;
        case NetJob::FETCH_FAMILY:    fetchFamily(request, result); break;
        default:                      result.error = NetError::CLIENT; break;
    }
}

// ============================================================================
// HTTP
// ============================================================================

int ApiClient::http(const char* endpoint, const char* body, const char* apiKey, NetResult& result) {
    char url[256];
    snprintf(url, sizeof(url), "%s%s", _baseUrl, endpoint);
    Serial.printf("[Api] %s %s\n", body ? "POST" : "GET", url);

    _responseBuffer[0] = '\0';

    HTTPClient client;
    client.setTimeout(HTTP_TIMEOUT_MS);
    if (!client.begin(*_secureClient, url)) {
        Serial.println("[Api] Could not start request");
        return -1;
    }

    static const char* collected[] = {"Date"};
    client.collectHeaders(collected, 1);
    client.addHeader("Content-Type", "application/json");
    client.addHeader("Accept", "application/json");
    if (apiKey != nullptr && apiKey[0] != '\0') {
        client.addHeader("X-API-Key", apiKey);
    }

    int httpCode = body ? client.POST(String(body)) : client.GET();

    if (httpCode > 0) {
        result.httpCode = (int16_t)httpCode;

        String payload = client.getString();
        size_t length = payload.length();
        if (length >= RESPONSE_BUFFER_SIZE) {
            length = RESPONSE_BUFFER_SIZE - 1;
        }
        memcpy(_responseBuffer, payload.c_str(), length);
        _responseBuffer[length] = '\0';

        // Every response carries the server's idea of the time.
        String dateHeader = client.header("Date");
        if (dateHeader.length() > 0) {
            result.serverTime = (int64_t)core::parseHttpDate(dateHeader.c_str());
        }
        Serial.printf("[Api] HTTP %d (%u bytes)\n", httpCode, (unsigned)length);
    } else {
        Serial.printf("[Api] Request failed: %s\n", client.errorToString(httpCode).c_str());
    }

    client.end();
    return httpCode;
}

bool ApiClient::classify(int httpCode, NetResult& result) {
    if (httpCode <= 0) {
        result.error = NetError::TRANSPORT;
    } else if (httpCode >= 200 && httpCode < 300) {
        result.error = NetError::OK;
        return true;
    } else if (httpCode == 401 || httpCode == 403) {
        result.error = NetError::AUTH;
    } else if (httpCode >= 500) {
        result.error = NetError::SERVER;
    } else {
        result.error = NetError::CLIENT;
    }
    return false;
}

// ============================================================================
// Jobs
// ============================================================================

void ApiClient::syncClock(NetResult& result) {
    result.ntpTime = (int64_t)_wifi->ntpTime();
    if (result.ntpTime > 0) {
        result.error = NetError::OK;
        return;
    }

    // NTP can be blocked on some networks. Any HTTPS response from the server
    // carries a Date header, so ask for one. The status code does not matter.
    Serial.println("[Api] NTP failed - reading the time from the server instead");
    http(ENDPOINT_TIME_PROBE, nullptr, nullptr, result);
    result.error = (result.serverTime > 0) ? NetError::OK : NetError::TRANSPORT;
}

void ApiClient::fetchAllowance(const NetRequest& request, NetResult& result) {
    char endpoint[200];
    snprintf(endpoint, sizeof(endpoint), ENDPOINT_SCREENTIME,
             request.familyId, request.childId, request.date);

    if (!classify(http(endpoint, nullptr, request.apiKey, result), result)) return;

    JsonDocument doc;
    if (deserializeJson(doc, _responseBuffer)) {
        result.error = NetError::PARSE;
        return;
    }

    // The server must be answering for the date that was asked for.
    const char* answeredDate = doc["date"] | "";
    if (strcmp(answeredDate, request.date) != 0) {
        Serial.printf("[Api] Allowance is for '%s', expected '%s'\n", answeredDate, request.date);
        result.error = NetError::PARSE;
        return;
    }

    JsonObject effective = doc["effectiveAllowance"];
    if (effective.isNull()) {
        result.error = NetError::PARSE;
        return;
    }

    if (effective["effectiveAllowedMinutes"].isNull()) {
        result.unlimited = true;
        result.allowanceMinutes = 0;
    } else {
        result.unlimited = false;
        int minutes = effective["effectiveAllowedMinutes"] | 0;
        result.allowanceMinutes = minutes > 0 ? (uint32_t)minutes : 0;
    }
    Serial.printf("[Api] Allowance for %s: %lu min (unlimited=%d)\n",
                  request.date, (unsigned long)result.allowanceMinutes, result.unlimited);
}

void ApiClient::fetchSchedule(const NetRequest& request, NetResult& result) {
    char endpoint[200];
    snprintf(endpoint, sizeof(endpoint), ENDPOINT_SCHEDULE, request.familyId, request.childId);

    if (!classify(http(endpoint, nullptr, request.apiKey, result), result)) return;

    JsonDocument doc;
    if (deserializeJson(doc, _responseBuffer)) {
        result.error = NetError::PARSE;
        return;
    }

    JsonObject schedule = doc["allowance"]["schedule"];
    if (schedule.isNull()) {
        result.error = NetError::PARSE;
        return;
    }

    // Index 0 = Sunday, to match tm_wday.
    static const char* const DAY_NAMES[7] = {
        "sunday", "monday", "tuesday", "wednesday", "thursday", "friday", "saturday"
    };
    for (int i = 0; i < 7; i++) {
        JsonObject day = schedule[DAY_NAMES[i]];
        if (day.isNull()) {
            result.weekMinutes[i] = WEEK_MINUTES_UNKNOWN;
        } else if (day["allowedMinutes"].isNull()) {
            result.weekMinutes[i] = WEEK_MINUTES_UNLIMITED;
        } else {
            int minutes = day["allowedMinutes"] | 0;
            if (minutes < 0) minutes = 0;
            if (minutes > 1440) minutes = 1440;
            result.weekMinutes[i] = (int16_t)minutes;
        }
    }
}

// The server stores one record per (family, child, startedAt). Sending the
// same session again updates that record, so an "active" report followed by
// a "completed" one, or a retried upload, never creates a duplicate.
void ApiClient::pushSession(const NetRequest& request, NetResult& result) {
    time_t start = (time_t)request.sessionStart;
    struct tm utc;
    gmtime_r(&start, &utc);

    char body[128];
    snprintf(body, sizeof(body),
             "{\"duration\":%lu,\"startedAt\":\"%04d-%02d-%02d %02d:%02d:%02dZ\",\"status\":\"%s\"}",
             (unsigned long)request.durationMinutes,
             utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
             utc.tm_hour, utc.tm_min, utc.tm_sec,
             request.sessionActive ? "active" : "completed");

    char endpoint[200];
    snprintf(endpoint, sizeof(endpoint), ENDPOINT_SESSION, request.familyId, request.childId);

    classify(http(endpoint, body, request.apiKey, result), result);
}

void ApiClient::requestGrant(const NetRequest& request, NetResult& result) {
    JsonDocument requestDoc;
    requestDoc["applicableDate"] = request.date;
    requestDoc["bonusMinutes"] = request.bonusMinutes;
    requestDoc["overrideWakeUpTime"] = nullptr;
    requestDoc["overrideBedTime"] = nullptr;
    requestDoc["status"] = "requested";

    char notes[64];
    if (request.childName[0] != '\0') {
        snprintf(notes, sizeof(notes), "requested by %s via screenie stick", request.childName);
    } else {
        copyText(notes, sizeof(notes), "requested via screenie stick");
    }
    requestDoc["notes"] = notes;

    char body[256];
    serializeJson(requestDoc, body, sizeof(body));

    char endpoint[200];
    snprintf(endpoint, sizeof(endpoint), ENDPOINT_GRANT, request.familyId, request.childId);

    if (!classify(http(endpoint, body, request.apiKey, result), result)) return;

    JsonDocument doc;
    if (deserializeJson(doc, _responseBuffer)) {
        result.error = NetError::PARSE;
        return;
    }

    const char* grantId = doc["grant"]["_id"] | "";
    if (grantId[0] == '\0') {
        result.error = NetError::PARSE;
        return;
    }
    copyText(result.id, sizeof(result.id), grantId);
    result.pending = true;
}

void ApiClient::pollGrant(const NetRequest& request, NetResult& result) {
    copyText(result.id, sizeof(result.id), request.id);

    char endpoint[96];
    snprintf(endpoint, sizeof(endpoint), ENDPOINT_GRANT_STATUS, request.id);

    if (!classify(http(endpoint, nullptr, request.apiKey, result), result)) return;

    JsonDocument doc;
    if (deserializeJson(doc, _responseBuffer)) {
        result.error = NetError::PARSE;
        return;
    }

    const char* status = doc["grant"]["status"] | "";
    int bonus = doc["grant"]["bonusMinutes"] | 0;
    result.bonusMinutes = bonus > 0 ? (uint32_t)bonus : 0;

    if (strcmp(status, "granted") == 0) {
        result.granted = true;
    } else if (strcmp(status, "rejected") == 0) {
        result.denied = true;
    } else {
        result.pending = true;
    }
    Serial.printf("[Api] Grant %s: %s\n", request.id, status);
}

void ApiClient::pairInit(NetResult& result) {
    if (!classify(http(ENDPOINT_DEVICE_CODE, nullptr, nullptr, result), result)) return;

    JsonDocument doc;
    if (deserializeJson(doc, _responseBuffer)) {
        result.error = NetError::PARSE;
        return;
    }

    const char* pairingCode = doc["pairingCode"] | "";
    if (pairingCode[0] == '\0') {
        result.error = NetError::PARSE;
        return;
    }
    copyText(result.id, sizeof(result.id), pairingCode);
    result.pending = true;
}

void ApiClient::pairPoll(const NetRequest& request, NetResult& result) {
    copyText(result.id, sizeof(result.id), request.id);

    char endpoint[96];
    snprintf(endpoint, sizeof(endpoint), "%s/%s", ENDPOINT_DEVICE_CODE, request.id);

    if (!classify(http(endpoint, "", nullptr, result), result)) return;

    JsonDocument doc;
    if (deserializeJson(doc, _responseBuffer)) {
        result.error = NetError::PARSE;
        return;
    }

    // Pairing lifecycle: issued -> linked -> paired, or expired.
    const char* status = doc["status"] | "";
    if (strcmp(status, "paired") == 0) {
        const char* apiKey = doc["apiKey"] | "";
        if (apiKey[0] == '\0') {
            result.error = NetError::PARSE;
            return;
        }
        copyText(result.apiKey, sizeof(result.apiKey), apiKey);
        copyText(result.username, sizeof(result.username), doc["userName"] | "User");
        result.granted = true;
    } else if (strcmp(status, "expired") == 0) {
        result.expired = true;
    } else {
        result.pending = true;
    }
    Serial.printf("[Api] Pairing status: %s\n", status);
}

void ApiClient::fetchFamily(const NetRequest& request, NetResult& result) {
    if (!classify(http(ENDPOINT_FAMILY, nullptr, request.apiKey, result), result)) return;

    JsonDocument doc;
    if (deserializeJson(doc, _responseBuffer)) {
        result.error = NetError::PARSE;
        return;
    }

    const char* familyId = doc["familyGroup"]["_id"] | "";
    if (familyId[0] == '\0') {
        result.error = NetError::PARSE;
        return;
    }
    copyText(result.familyId, sizeof(result.familyId), familyId);

    result.memberCount = 0;
    JsonArray members = doc["members"];
    for (JsonObject member : members) {
        if (result.memberCount >= NET_MAX_MEMBERS) break;

        const char* position = member["position"] | "";
        if (strcmp(position, "child") != 0) continue;

        const char* name = member["name"] | "";
        NetFamilyMember& out = result.members[result.memberCount++];
        copyText(out.id, sizeof(out.id), member["userId"] | "");
        copyText(out.name, sizeof(out.name), name);
        copyText(out.avatarName, sizeof(out.avatarName), member["avatarName"] | "");
        out.initial = name[0] ? name[0] : '?';
    }
    Serial.printf("[Api] Family %s: %d children\n", result.familyId, result.memberCount);
}
