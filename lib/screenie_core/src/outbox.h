/**
 * outbox.h - Finished sessions waiting to be confirmed by the server.
 *
 * Sessions are added when they end and removed only when the server accepts
 * them, so a session that ends while offline is not lost. Persisted as one blob.
 */
#ifndef OUTBOX_H
#define OUTBOX_H

#include <stdint.h>
#include <string.h>

constexpr uint32_t OUTBOX_MAGIC = 0x534F5554;  // "SOUT"
constexpr uint8_t OUTBOX_CAPACITY = 12;

struct OutboxEntry {
    int64_t  start;             // UTC epoch when the session started
    uint32_t durationSeconds;
    char     childId[32];
};

struct Outbox {
    uint32_t magic;
    uint16_t size;
    uint8_t  count;
    uint8_t  reserved;
    OutboxEntry entries[OUTBOX_CAPACITY];

    void clear() {
        memset(this, 0, sizeof(Outbox));
        magic = OUTBOX_MAGIC;
        size = (uint16_t)sizeof(Outbox);
    }

    bool isValid() const {
        return magic == OUTBOX_MAGIC && size == sizeof(Outbox) && count <= OUTBOX_CAPACITY;
    }

    bool isEmpty() const { return count == 0; }

    /** Add a session. When full, the oldest entry is dropped to make room. */
    void push(int64_t start, uint32_t durationSeconds, const char* childId) {
        if (start <= 0 || durationSeconds == 0 || childId == nullptr || childId[0] == '\0') {
            return;
        }
        if (count >= OUTBOX_CAPACITY) {
            pop();
        }
        OutboxEntry& entry = entries[count++];
        entry.start = start;
        entry.durationSeconds = durationSeconds;
        strncpy(entry.childId, childId, sizeof(entry.childId) - 1);
        entry.childId[sizeof(entry.childId) - 1] = '\0';
    }

    /** Oldest entry, or nullptr when empty. */
    const OutboxEntry* front() const {
        return count > 0 ? &entries[0] : nullptr;
    }

    /** Remove the oldest entry. */
    void pop() {
        if (count == 0) return;
        for (uint8_t i = 1; i < count; i++) {
            entries[i - 1] = entries[i];
        }
        count--;
        memset(&entries[count], 0, sizeof(OutboxEntry));
    }
};

#endif // OUTBOX_H
