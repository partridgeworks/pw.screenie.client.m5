/**
 * core_log.h - Logging shim for the hardware-independent core.
 *
 * On the device this prints to Serial. In host unit tests it compiles to nothing.
 */
#ifndef CORE_LOG_H
#define CORE_LOG_H

#ifdef ARDUINO
#include <Arduino.h>
#define CORE_LOG(...) Serial.printf(__VA_ARGS__)
#else
#define CORE_LOG(...) do { } while (0)
#endif

#endif // CORE_LOG_H
