# Screenie M5 client: architecture overview

Firmware for the M5StickC Plus2 screen time tracker.

The design has three rules:

1. **One owner for each fact.** The clock, the state of "today", and the decision to sleep each have exactly one owner.
2. **Network work never runs on the main loop.** It runs on a background task and reports back with a result.
3. **Screens are views.** They draw state and turn button presses into actions. They make no decisions about the day, the allowance or the clock, and they do no network I/O.

---

## Layers

```
 buttons ─┐
 1s tick ─┼─> App (main loop) ─┬─> ScreenManager -> Screens (views)
 results ─┘                    ├─> DayManager + ScreenTimer   (today's state)
    ^                          ├─> ClockService               (time and trust)
    │                          ├─> PowerPolicy                (sleep decision)
    │                          └─> SyncService ── request ──> NetWorker task
    └──────────────────────────────────────── result ──────── (WifiLink, ApiClient)
```

### Hardware-independent core (`lib/screenie_core/`)

Plain C++ with no M5 or Arduino dependencies. Covered by host unit tests (`pio test -e native`).

| File | Purpose |
|---|---|
| `core_time.*` | "Now", local date key (`YYYYMMDD`), clock trust rule, sync-due rule, HTTP `Date` parsing |
| `screen_timer.*` | Consumed-time timer: `remaining = allowance - (completed sessions + current session)` |
| `day_state.*` | `DayRecord` (the single persisted record of today) and `DayManager` (the only code that starts a new day) |
| `outbox.h` | Finished sessions waiting for the server to confirm them |
| `power_policy.h` | `PowerPolicy` (may the device sleep?) and `Backoff` (retry delays) |

### Device services (`src/`, `include/`)

| Class | Purpose |
|---|---|
| `App` | Owns everything below. Runs the main loop. The only place decisions are made. |
| `ClockService` | Reads the clock chip, decides whether the time is trusted, applies network time. Main loop only. |
| `SyncService` | Holds the list of network work wanted, submits one job at a time, retries with backoff, reports `SyncEvent`s. |
| `NetWorker` | FreeRTOS task (core 0) that executes one `NetRequest` and returns one `NetResult`. |
| `WifiLink` | Joins WiFi on demand and drops it after `WIFI_KEEPALIVE_MS` idle. Network task only. |
| `ApiClient` | Stateless REST client. Network task only. |
| `PersistenceManager` | NVS storage: pairing session, `DayRecord` blob, `Outbox` blob, last clock sync, brightness. |
| `AppState` | Pairing session (API key, family, selected child) and the WiFi status for the header icon. |
| `ScreenManager` | Screen lifecycle, navigation history, button routing, the dialog overlay, event delivery. |

---

## Time and the day

- The clock chip and all stored timestamps are **UTC**. Day boundaries and the displayed date use `APP_TIMEZONE` (UK local time).
- A day is identified by its **date key** (`YYYYMMDD`), never by a weekday number.
- At boot `ClockService` decides whether the clock is **trusted**. It is not trusted if the chip's voltage-low flag is set (it lost power), the time is before `CLOCK_MIN_VALID_EPOCH`, no network sync has ever been recorded, or the time is earlier than the last recorded sync.
- While the clock is untrusted: the stored record is loaded but not acted on, the timer cannot be started, no date is shown, and a clock sync is requested on every wake until one succeeds. Time comes from NTP, or from the server's HTTP `Date` header if NTP is unavailable.
- `DayManager::reconcile()` is the only code that starts a new day. `App` calls it at boot, after every clock sync, and once a second while awake. On a new day it closes any session still running, zeroes the consumed time, and falls back to the cached weekly schedule (marked stale) until the server answers.

## State across sleep, reboot and power loss

`DayRecord` is saved to NVS whenever it changes, including when a session **starts**. Waking from deep sleep, a cold boot and recovery after a crash all restore from that one record. Nothing is kept in deep-sleep (RTC) memory.

## Network

`SyncService` expresses everything as a want:

| Want | When |
|---|---|
| Sync clock | Clock untrusted, or 72 h since the last sync, or requested (Refresh, logout) |
| Fetch today's allowance | New day, allowance unknown or stale, last fetch over an hour old, after a grant, Refresh |
| Fetch weekly schedule | New day, or schedule incomplete (offline fallback) |
| Announce session in progress | A running session is 5 seconds old (it can no longer be cancelled) and has not been announced. Optional: nothing depends on it. |
| Upload finished session | Outbox not empty. Removed only when the server accepts it. |
| Poll "more time" request | Every 10 s for 5 minutes after asking, then once per wake until the day ends |
| Pairing, family list | While the login or select-child screen needs them |

A failure leaves the want outstanding and is retried with a backoff (5 s, 15 s, 30 s, 60 s). It never opens a blocking dialog. The main screen shows one status line instead (see `App::statusBanner()`):

- WiFi not configured
- Not linked (server rejected the API key)
- Needs WiFi to set the clock
- Needs WiFi to get today's time
- Offline, using saved allowance
- Asked for more time
- Battery low

The network task receives everything it needs in the request, including the API key, and never touches application state.

## Sleep

`PowerPolicy` is the only place that decides. The inactivity timer (`AUTO_SLEEP_DURATION_SECS`) always runs. Dialogs and menus do **not** keep the device awake. The only things that delay sleep, each with an upper bound:

- The timer is running with less than `SLEEP_MIN_REMAINING_SECS` left (the device stays on to sound the alarm).
- A network request is in flight (at most `NET_BUSY_MAX_AWAKE_MS`).
- Pairing is in progress, or a "more time" request was made in the last 5 minutes.

Deep sleep wakes on Button A, and on a timer shortly before a running session expires. GPIO 4 is held to keep the power latch on.

## Screens

All screens inherit from `Screen`:

- `onEnter()` / `onExit()` / `onResume()`: lifecycle
- `update()` / `draw()`: per-loop refresh and full redraw
- `onButtonA/B/Power/PowerHold()`: input
- `onAppEvent()`: something changed in the background (`STATE_CHANGED`, pairing and family results)

| Screen | Purpose |
|---|---|
| `MainScreen` | Timer, progress bar, status line, menu |
| `LoginScreen` | QR code and numeric code for pairing |
| `SelectChildScreen` | Choose which child the device tracks |
| `SettingsScreen`, `BrightnessScreen`, `SystemInfoScreen` | Settings |
| `ParentScreen` | Password-protected: reset today's time, change child, wipe and reset |

Button routing: dialog if visible, otherwise the current screen (which routes to its menu if open).

| Button | Action |
|---|---|
| A (front) | Primary action, start or stop the timer, activate menu item |
| B (side) | Open menu, next item |
| Power | Back, close menu. Hold to power off (the running session is saved first). |

## Pairing

Device-code flow: `GET pairing/devicecode` returns a code, shown as a QR code. The device polls `POST pairing/devicecode/{code}` every 5 seconds until the status is `paired` (API key returned), `expired`, or 5 minutes pass.

## Main loop

```cpp
void App::tick() {
    M5.update();            // buttons -> ScreenManager
    _sync.tick(nowMs);      // collect a network result, start the next job
    checkTimer();           // expiry and warning beeps
    onSecond(nowMs);        // day reconcile, WiFi icon, save if changed
    _screens->update();     // refresh the display
    // PowerPolicy: sleep if nobody is using the device
}
```

## Testing

- `pio test -e native` runs the unit tests for `lib/screenie_core` on the host.
- `pio run` builds the firmware.
- WiFi, TLS, the clock chip, deep sleep, the display and buttons can only be tested on a device.

## Known limits

- TLS certificate checking is disabled (`setInsecure()` in `api_client.cpp`).
- The server identifies a session by child and start time, so the "in progress" report, the finished report and any retries all update one record. This needs the server version that supports session `status`. Against an older server, each report creates a separate record.
- Consumed time is device-local: the server's record of sessions is not read back.
- The timezone is fixed in `config.h` (`APP_TIMEZONE`).
