This is the Screenie client application, an embedded application running on an M5StickC-Plus 2 device which is an ESP32-S3 device.

# Purpose
Screenie is a screen time tracker for children. It connects via WiFi to sync time and displays remaining daily screen time with a countdown timer and progress bar.  See https://screenie.org for more information.

# Data Trust Model
The app uses a client/server architecture, but with clear separation of data trust boundaries:

- Screenie web server: Acts as the Single Source of truth for screen time allowances (one way sync to screenie devices on request)

- Screenie device (only ever ONE device per child in a family) - Acts as the Single Source of truth for screen time consumption.  (one way sync to web server, but not guaranteed to happen)


# Platform and Build System
The application uses PlatformIO to manage libraries and to compile the code. See the README.md for setup instructions.

# Hardware
The application runs on an M5StickC-Plus 2 device. M5Unified auto-detects the board type.

## Buttons
There are three buttons (assuming holding device in landscape, rotated 180°):
- **Button A (BtnA)** - Front button on the face of the device
- **Button B (BtnB)** - Side button at the top of the device
- **Button C / Power (BtnPWR)** - Button on the bottom, doubles as power button

### Button API Notes
- Use `M5.BtnA.wasClicked()` for short clicks, `M5.BtnA.wasHold()` for long press
- BtnPWR only supports `wasClicked()` and `wasHold()` (not wasPressed/wasReleased)
- Must call `M5.update()` every loop iteration for button detection

## Other hardware
- SoC: ESP32-PICO-V3-02@Dual-Core Processor, up to 240MHz
- Flash: 8MB
- PSRAM: 2MB
- Wi-Fi: 2.4 GHz Wi-Fi
- LCD Screen: 1.14-inch, 135 x 240 Colorful TFT LCD, ST7789v2 (landscape: 240x135)
- RTC: BM8563
- Buzzer: Onboard Buzzer
- IMU: MPU6886
- Battery: 200mAh@3.7V

# Purpose
Screen time tracker for children. Connects via WiFi for NTP time sync, displays remaining daily screen time with countdown timer and progress bar.

# Building and Uploading
Uses PlatformIO. Build with `~/.platformio/penv/bin/pio run`, upload with `~/.platformio/penv/bin/pio run -t upload`.

---

# Best Practices

## M5Unified / M5GFX
- Use `M5.begin(cfg)` with auto-detection, not device-specific wrappers
- Use `M5.delay()` instead of `delay()` for proper timing
- Check landscape mode: `if (M5.Display.width() < M5.Display.height()) { M5.Display.setRotation(M5.Display.getRotation() ^ 1); }`

## Display Drawing (M5GFX)
- Batch drawing operations with `_display.startWrite()` / `_display.endWrite()`
- Call `_display.waitDisplay()` before drawing to prevent tearing
- Call `_display.display()` after drawing to flush buffer to screen
- Use `fillRoundRect()` for modern UI elements

## Button Handling
- Prefer `wasClicked()` over `wasPressed()`/`wasReleased()` for reliable detection
- Use `wasHold()` for long-press actions (built-in timing)
- Access power button via `M5.BtnPWR` (limited methods available)

## Screen Time Tracking Model
- Uses **consumed time model**: tracks time used, not time remaining
- Remaining time = allowance - (completed sessions today + current session)
- Today's state is one `DayRecord` (see `lib/screenie_core/src/day_state.h`), saved to NVS whenever it changes, including when a session starts
- A day is identified by its local date key (`YYYYMMDD`), never by a weekday number
- Only `DayManager::reconcile()` starts a new day
- Finished sessions go to the `Outbox` and are uploaded in the background

## Clock
- Only `ClockService` touches `M5.Rtc`. The clock chip and stored timestamps are UTC
- The clock is untrusted after power loss until a network sync succeeds. Do not act on dates while `ClockService::isTrusted()` is false

## Network
- All network I/O runs on the `NetWorker` task. Never call WiFi or HTTP from the main loop or from a screen
- Ask `SyncService` for work and react to the event that comes back
- A network failure is a state shown in the status line and retried. Do not open a blocking dialog for it

## Deep Sleep
- `PowerPolicy` decides when to sleep. Dialogs and menus do not keep the device awake
- Refuses sleep if the timer is running AND < 10 minutes remain
- Wake sources: Button A (EXT0) and timer (wakes 10 minutes before expiry)
- No state is kept in `RTC_DATA_ATTR` variables. Everything is restored from NVS
- Power off goes through `App::powerOff()` so the running session is saved first
- Must hold GPIO 4 during sleep to keep power mosfet on

---

# Code Structure

> **See [docs/ARCHITECTURE_README.md](../docs/ARCHITECTURE_README.md) for full architecture overview.**

## Key Modules

| Module | Purpose |
|--------|---------|
| `App` | Application controller: owns the services, runs the main loop, makes decisions |
| `ClockService` | Time, date and whether the clock is trusted |
| `DayManager` / `ScreenTimer` | Today's allowance, consumed time and running session |
| `SyncService` | What network work is wanted, retries, results |
| `NetWorker` / `WifiLink` / `ApiClient` | Background network task |
| `PowerPolicy` | Sleep decision |
| `ScreenManager` | Screen lifecycle, transitions, button routing, dialogs |
| `AppState` | Pairing session and WiFi status |
| `PersistenceManager` | ESP32 NVS storage |

## Screens

| Screen | Purpose |
|--------|---------|
| `LoginScreen` | QR code + numeric code for device pairing |
| `SelectChildScreen` | Choose which child is using device |
| `MainScreen` | Timer display, progress bar, main UI |
| `SyncScreen` | Spinner during network operations |

## File Organization

```
lib/screenie_core/src/   # Hardware-independent logic, unit tested on the host
include/, src/           # Device services, App, UI helpers
include/screens/, src/screens/
test/test_core/          # Host unit tests (pio test -e native)
```

## Main Loop Pattern

`setup()` calls `App::instance().begin()` and `loop()` calls `App::instance().tick()`.
See docs/ARCHITECTURE_README.md.
