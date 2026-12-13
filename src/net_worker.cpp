/**
 * net_worker.cpp - Background task that performs all network I/O.
 */
#include "net_worker.h"
#include "config.h"

NetWorker::NetWorker()
    : _requests(nullptr)
    , _results(nullptr)
    , _task(nullptr)
    , _busy(false)
{
}

bool NetWorker::begin() {
    // One request at a time, so both queues hold a single item.
    _requests = xQueueCreate(1, sizeof(NetRequest));
    _results = xQueueCreate(1, sizeof(NetResult));
    if (_requests == nullptr || _results == nullptr) {
        Serial.println("[Net] ERROR: could not create queues");
        return false;
    }

    _api.begin(_wifi);

    // Core 0 hosts the WiFi stack. The Arduino loop runs on core 1.
    BaseType_t created = xTaskCreatePinnedToCore(
        taskEntry, "net", NET_TASK_STACK_BYTES, this, 1, &_task, 0);
    if (created != pdPASS) {
        Serial.println("[Net] ERROR: could not create task");
        return false;
    }

    Serial.println("[Net] Network task started");
    return true;
}

bool NetWorker::submit(const NetRequest& request) {
    if (_requests == nullptr || _busy) {
        return false;
    }
    _busy = true;
    if (xQueueSend(_requests, &request, 0) != pdTRUE) {
        _busy = false;
        return false;
    }
    return true;
}

bool NetWorker::poll(NetResult& result) {
    if (_results == nullptr) {
        return false;
    }
    if (xQueueReceive(_results, &result, 0) != pdTRUE) {
        return false;
    }
    _busy = false;
    return true;
}

void NetWorker::taskEntry(void* self) {
    static_cast<NetWorker*>(self)->run();
}

void NetWorker::run() {
    // Kept off the task stack: together these are well over 1 KB.
    static NetRequest request;
    static NetResult result;

    for (;;) {
        if (xQueueReceive(_requests, &request, pdMS_TO_TICKS(1000)) == pdTRUE) {
            _api.execute(request, result);
            // The result queue is always empty here: the main loop collects
            // each result before it can submit the next request.
            xQueueSend(_results, &result, portMAX_DELAY);
        } else {
            _wifi.disconnectIfIdle();
        }
    }
}
