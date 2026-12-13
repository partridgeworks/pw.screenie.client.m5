/**
 * net_worker.h - Background task that performs all network I/O.
 *
 * The main loop submits a NetRequest and later collects a NetResult. WiFi
 * joins, TLS handshakes and HTTP timeouts therefore never block buttons,
 * the timer or the display. One request runs at a time.
 */
#ifndef NET_WORKER_H
#define NET_WORKER_H

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>

#include "net_types.h"
#include "network.h"
#include "api_client.h"

class NetWorker {
public:
    NetWorker();

    /** Create the queues and start the task. @return false if out of memory */
    bool begin();

    /** True while a request is queued or running. */
    bool isBusy() const { return _busy; }

    /** Queue a request. @return false if one is already in progress */
    bool submit(const NetRequest& request);

    /** Collect a finished result, if there is one. Never blocks. */
    bool poll(NetResult& result);

    /** WiFi state for the header icon. */
    NetworkStatus wifiStatus() const { return _wifi.status(); }

private:
    WifiLink _wifi;
    ApiClient _api;
    QueueHandle_t _requests;
    QueueHandle_t _results;
    TaskHandle_t _task;
    volatile bool _busy;

    static void taskEntry(void* self);
    void run();
};

#endif // NET_WORKER_H
