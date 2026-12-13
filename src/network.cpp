/**
 * network.cpp - WiFi link management (runs on the network task).
 */
#include "network.h"

#include <Arduino.h>
#include <WiFi.h>
#include <esp_sntp.h>

WifiLink::WifiLink()
    : _status(NetworkStatus::DISCONNECTED)
    , _lastUseMs(0)
{
}

bool WifiLink::isConnected() const {
    return WiFi.status() == WL_CONNECTED;
}

bool WifiLink::ensureConnected() {
    if (isConnected()) {
        _lastUseMs = millis();
        _status = NetworkStatus::CONNECTED;
        return true;
    }

    if (!isWifiConfigured()) {
        Serial.println("[WiFi] Not configured - copy credentials.example.h to credentials.h");
        _status = NetworkStatus::ERROR;
        return false;
    }

    Serial.printf("[WiFi] Connecting to '%s'...\n", WIFI_SSID);
    _status = NetworkStatus::CONNECTING;

    WiFi.mode(WIFI_STA);
    WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

    uint32_t startMs = millis();
    while (WiFi.status() != WL_CONNECTED) {
        if (millis() - startMs > WIFI_CONNECT_TIMEOUT_MS) {
            Serial.println("[WiFi] Connection timed out");
            WiFi.disconnect(true);
            WiFi.mode(WIFI_OFF);
            _status = NetworkStatus::ERROR;
            return false;
        }
        delay(100);
    }

    Serial.printf("[WiFi] Connected, IP %s\n", WiFi.localIP().toString().c_str());
    _status = NetworkStatus::CONNECTED;
    _lastUseMs = millis();
    return true;
}

void WifiLink::disconnectIfIdle() {
    if (!isConnected()) {
        if (_status == NetworkStatus::CONNECTED) {
            // The link dropped by itself.
            _status = NetworkStatus::DISCONNECTED;
        }
        return;
    }
    if (millis() - _lastUseMs > WIFI_KEEPALIVE_MS) {
        Serial.println("[WiFi] Idle - disconnecting");
        disconnect();
    }
}

void WifiLink::disconnect() {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    _status = NetworkStatus::DISCONNECTED;
}

time_t WifiLink::ntpTime() {
    if (!isConnected()) {
        return 0;
    }

    Serial.println("[WiFi] Requesting time from NTP...");

    // The SNTP client is driven directly, not through configTime(), so the
    // process timezone set by ClockService is left alone.
    if (sntp_enabled()) {
        sntp_stop();
    }
    sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
    sntp_setoperatingmode(SNTP_OPMODE_POLL);
    sntp_setservername(0, (char*)NTP_SERVER1);
    sntp_setservername(1, (char*)NTP_SERVER2);
    sntp_setservername(2, (char*)NTP_SERVER3);
    sntp_init();

    uint32_t startMs = millis();
    bool synced = false;
    while (millis() - startMs < NTP_SYNC_TIMEOUT_MS) {
        if (sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED) {
            synced = true;
            break;
        }
        delay(100);
    }
    sntp_stop();
    _lastUseMs = millis();

    if (!synced) {
        Serial.println("[WiFi] NTP timed out");
        return 0;
    }

    time_t now = time(nullptr);
    if (now < (time_t)CLOCK_MIN_VALID_EPOCH) {
        Serial.println("[WiFi] NTP returned an implausible time");
        return 0;
    }
    Serial.printf("[WiFi] NTP time: %ld\n", (long)now);
    return now;
}
