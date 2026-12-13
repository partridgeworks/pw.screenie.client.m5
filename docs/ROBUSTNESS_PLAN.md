# Screenie M5 client: bug review and robustness plan

Status: implemented (Phases 0 to 2, device side only). Builds and passes host unit tests. Not yet run on a device. See section 7 for what was built, what differs from this plan, and what to test.

Basis: a read of the firmware source and the relevant server routes. Nothing was run on a device, so the root causes below are derived from the code, not reproduced. Each has a quick confirmation step.

Read in full: `main.cpp`, `network.cpp`, `timer.cpp`, `session_manager.cpp`, `app_state.cpp`, `screen_manager.cpp`, `main_screen.cpp`, `parent_screen.cpp`, `api_client.cpp`, `polling_manager.cpp`. Read in part: `dialog.cpp`, `ui.cpp`, `persistence.cpp`, `login_screen.cpp`, `select_child_screen.cpp`. Not read: settings, brightness, system info and sync screens, `menu.cpp`.

---

## 1. Summary

- **B1** is a logic bug in the "is an NTP sync needed?" check. After the battery drains, the hardware clock restarts in the past, the check computes a negative "hours since last sync", and concludes no sync is needed. This repeats on every boot, so the device never recovers by itself. The manual "Refresh" menu item uses the same check, so it cannot fix it either. "Wipe & Reset" works because it is the only path that forces a sync.
- **B2** is deliberate code: auto-sleep is skipped whenever a dialog or menu is showing. There is also a second, hidden cause: a legacy dialog flag that is set but never cleared, which disables auto-sleep until reboot.
- **B2 causes B1.** A device that hits a sync error (for example, a new day away from home WiFi) shows a "Try Again" dialog with no other exit, never sleeps, drains the battery, loses its clock, and lands in B1.
- **B3** is justified. The same facts (what day it is, how much is used, what the allowance is) are held in four places, network calls block the main loop for up to 20 seconds, and business logic lives inside screen `onEnter()` handlers. That is why both bugs were easy to introduce and hard to see.

Recommendation: ship a small set of targeted fixes first (section 4), then do the restructuring in two further phases (section 5). The targeted fixes resolve B1 and B2 without the restructuring. The restructuring removes the class of bug.

---

## 2. Root causes

### B1: stuck on wrong date after battery drain

Sequence on the first boot after a full drain:

1. The BM8563 clock chip lost power, so it restarts at its reset date (around 2000-01-01) and sets its "voltage low" flag. `M5.begin()` copies that time into the system clock. Nothing in the firmware reads the flag.
2. `setup()` navigates to the main screen **before** any time sync (`main.cpp:753`, sync is at `main.cpp:756`). `MainScreen::onEnter()` runs the day-change check against the bogus date (`main_screen.cpp:68`).
   - If the bogus weekday differs from the stored one (6 in 7 chance), it clears today's consumed time and fetches the allowance for the bogus date. `getTodayDateString()` reads the clock chip directly (`api_client.cpp:224`), so the request is for `on-date/2000-01-01`. The server accepts any valid date and returns the base allowance for that weekday with no grants. This is the **wrong allowance**.
   - Otherwise it keeps the stale cached allowance and stale consumed time from before the drain.
3. `performStartupTimeSync()` then calls `syncTimeAndSetRTC(force=false)`. `isNtpSyncNeeded()` (`network.cpp:222-245`) computes `now(2000) - lastNtpSync(2026)`, gets a large negative number, compares it to 72 hours, and returns "not needed". `syncTimeAndSetRTC` returns `true`, so no error is shown.
4. The clock keeps counting from 2000. Every later boot, wake, and manual Refresh repeats step 3. The check only passes again once the bogus clock exceeds the stored sync time plus 72 hours, which is decades away.

The workaround works because `handleLogout()` zeroes the stored sync time and calls `syncTimeAndSetRTC(true)` (`parent_screen.cpp:368-374`, added in commit `162dd2e`).

Even with step 3 fixed, step 2 has already used the wrong date, and nothing re-evaluates the day after the clock is corrected. Both need fixing.

Confirm on a device: set the clock chip to 2000-01-01 over serial (or drain it), reboot, and look for the log line `NTP sync not needed - only -NNNNNN hours since last sync`.

### B2: does not sleep while an error dialog is shown

`checkAutoSleep()` returns early if a dialog or menu is open (`main.cpp:415-423`). There is no timeout on that state, so a dialog left on screen keeps the device awake until the battery is empty.

Three things make it worse:

- **The "Sync Failed" dialog has one button, "Try Again"** (`main_screen.cpp:758-792`). When offline, each press blocks for up to 20 seconds and re-shows the same dialog. There is no way to dismiss it, so the device is unusable and awake.
- **A legacy flag is never cleared.** "Sleep now" with under 10 minutes left calls `ui->showInfoDialog("Cannot Sleep")` (`main.cpp:275`), which sets `UI::_infoDialogVisible`. `dismissInfoDialog()` has no callers anywhere. After that dialog has been shown once, `checkAutoSleep()` returns early for good (`main.cpp:416`). Buttons are not routed to this dialog either, so Button A acts on the timer underneath.
- **The screen stops updating while a dialog is visible** (`screen_manager.cpp:166-170`). The timer does not expire and warning beeps do not play until the dialog is dismissed.

---

## 3. How the services are defined today

| Concern | Where | Notes |
|---|---|---|
| Main loop | `main.cpp` `loop()` | Polls buttons, then `screenManager.update()`, `networkManager.update()`, `pollingManager.update()`, battery, auto-sleep. |
| Sleep and wake | `main.cpp` free functions | Eight `RTC_DATA_ATTR` globals carry timer state across deep sleep. Screens reach `tryGoToSleep()` through `extern`. |
| Clock | No owner | `time()`, `M5.Rtc`, and `localtime_r` are called directly from six files. No notion of "clock is trusted". |
| WiFi | `NetworkManager` | Blocking connect (10 s). Keep-alive of 120 s. "Polling mode" flag holds WiFi on. `withConnection()` always force-disconnects. |
| HTTP | `ApiClient` | Blocking, 10 s timeout, called from the UI loop. About 200 lines are mock responses. |
| Polling | `PollingManager` | Timer-driven, but each poll is a blocking HTTP call. One poll at a time. |
| Timer | `ScreenTimer` + `SessionManager` | Sound design: timestamps, consumed-time model. `SessionManager` is a thin wrapper that also pushes sessions to the API. |
| App state | `AppState` singleton | Holds session and screen-time data. Several fields (`remainingSeconds`, `usedTodaySeconds`, `isActive`) duplicate the timer and are not kept in step. |
| Persistence | `PersistenceManager` | One NVS key per value. Day identity is stored three times as a weekday number. |
| Screens | `ScreenManager` + eight screens | Screens do network calls and day logic inside `onEnter()`. |
| Dialogs | `Dialog` (new) and `UI::showInfoDialog` (legacy) | Two systems. Only the new one receives button input. |

What is good and should be kept: the consumed-time timer model, the screen and dialog classes as views, the NVS wrapper, the keep-alive idea.

What makes it brittle:

1. **No single owner for "what day is it, and is the clock right?"** The answer is recomputed ad hoc from an unvalidated clock, in a screen handler.
2. **Network work runs on the UI loop.** A stop-timer press while offline freezes the device for up to 20 seconds (connect timeout plus HTTP timeout). Button presses in that window are lost.
3. **Errors are modal.** A failed sync becomes a dialog that blocks the timer, the screen, and sleep, instead of a state that is retried.
4. **Sleep policy is a list of exceptions** scattered across `main.cpp`, with no upper bound on any of them.
5. **Dead and duplicate code**: `SyncManager` (all stubs), `SessionSnapshot` and `restoreFromSnapshot` (a snapshot is built at `main.cpp:216-221` and discarded), the legacy dialog, mock paths.

---

## 4. Other defects found

Ordered by impact. "Likely" means inferred from code and worth a device check.

| # | Defect | Where | Effect |
|---|---|---|---|
| D1 | Button A on the QR pairing screen runs a "test mode" shortcut that fakes a successful login with the key `mock-api-key-login` and saves it. | `login_screen.cpp:187-197`, `:313-325` | A child pressing the front button during pairing leaves the device "logged in" with a key the server rejects. Every later call fails. |
| D2 | If loading children fails, the screen falls back to mock children ("Sophie", "Oliver", "Emma"). | `select_child_screen.cpp:57-66` | A fake child ID can be selected and persisted. |
| D3 | A running session exists only in deep-sleep memory. Long-pressing power calls `M5.Power.powerOff()` without stopping or saving it. | `main_screen.cpp:281-290`, `session_manager.cpp:171-181` | Likely: start timer, use the screen, hold power, and the session is never counted. A crash or brown-out does the same. |
| D4 | Day identity is a weekday number (0 to 6). | `main.cpp:201`, `app_state.cpp:103`, `persistence.cpp:604-626` | A device left asleep for exactly 7 days sees "same day" and keeps last week's consumed time and allowance. |
| D5 | The day boundary is UTC midnight (`NTP_TIMEZONE "GMT0"`). The server's `today` uses server-local time and has no family timezone. | `config.h:188`, `effectiveAllowance.ts:140` | In UK summer the new allowance appears at 01:00. In other timezones the day is wrong for hours. |
| D6 | Auto-sleep ignores in-flight polling. | `main.cpp:403-432` | A "more time" request is abandoned after 90 s. On wake the cached allowance is used, so a grant never shows until manual Refresh. The QR pairing screen also sleeps after 90 s. |
| D7 | `completePolling()` never ends polling mode (the call is commented out). | `polling_manager.cpp:373-374` | After any poll that finishes by itself, WiFi stays on for the rest of the wake period. |
| D8 | Sessions are pushed once, with no retry. The device never reads used time back from the server. | `session_manager.cpp:242-276`, `api_client.cpp:621` | Offline sessions never reach the server. Consumed time is device-local, so the B1 bogus day change hands out a fresh allowance. |
| D9 | A session running across a day change during sleep is zeroed without being pushed. | `main.cpp:203-211` | Session lost. |
| D10 | Day change is only checked in `MainScreen::onEnter()`. | `main_screen.cpp:60-90` | Not detected while awake across midnight, or when returning from Settings (`onResume`). |
| D11 | HTTP 401 and 403 are treated the same as "offline". | `api_client.cpp` throughout | A revoked key gives an endless "Try Again" instead of a prompt to re-pair. |
| D12 | TLS certificate checking is off (`setInsecure()`), marked "for development". | `api_client.cpp:52` | The API key is sent to whoever answers. Security issue, separate from this plan. |
| D13 | `withConnection()` connects, then force-disconnects, even if a keep-alive or poll is active. Refresh then reconnects for the allowance fetch. | `network.cpp:203-216`, `main_screen.cpp:808-815` | Two WiFi connects per Refresh, and it can cut a poll. |
| D14 | No low-battery handling. | none | No warning and no save before brown-out, which feeds D3 and B1. |

---

## 5. Proposed fixes

### Phase 0: targeted fixes (small, ship first)

These resolve B1 and B2 and the worst items above with no restructuring.

**B1**

1. Add a clock validity test and use it everywhere a date is needed. The clock is untrusted if any of these hold: the chip's voltage-low flag is set (`M5.Rtc.getVoltLow()`), the time is before the firmware build date, or the time is before the stored last-sync time.
2. In `isNtpSyncNeeded()`, return "needed" when the clock is untrusted or the elapsed time is negative.
3. Reorder boot: validate clock, sync if needed, then evaluate the day, then show the main screen. Move the day evaluation out of `MainScreen::onEnter()` into one function, `reconcileDay()`, called on boot, on wake, after every successful time sync, and once a minute while awake.
4. When a sync moves the clock by more than a few minutes, re-run `reconcileDay()` and rebase a running session (`newStart = newNow - elapsed`).
5. If the clock is untrusted and sync fails, do not guess. Show "Needs WiFi to set the clock", do not fetch or reset anything, sleep normally, retry on each wake.
6. Use the server as a second time source: read the `Date` header from any API response. This covers networks that block NTP.
7. Server guard: reject an `on-date` request more than two days from server time with a 409 that carries the server time, so an old firmware cannot be served an allowance for the year 2000.

**B2**

1. Dialogs and menus no longer block sleep. The inactivity timer always runs. On timeout: close the menu, auto-dismiss information and error dialogs, and take the safe default on confirm dialogs ("Don't pause", "OK").
2. The only things allowed to delay sleep, each with a hard upper bound: a running timer with under 10 minutes left (existing rule), an active pairing or more-time poll (bounded by its 5-minute timeout), a network call in flight.
3. Replace the "Try Again"-only dialog with "Try Again" and "Later". "Later" keeps the last known allowance and marks it as stale on screen.
4. Delete `UI::showInfoDialog` and its flag. Route "Cannot Sleep" through the `ScreenManager` dialog.
5. Keep the timer updating while a dialog is visible, so expiry and warnings still fire.

**Also in this phase**

- D1, D2: remove the test shortcut and the mock fallbacks from release builds (behind a build flag).
- D3: write the session start time to NVS when a session starts, clear it on stop. Restore on any boot. Stop and save the session before power-off.
- D7: call `endPollingMode()` in `completePolling()`.
- D11: treat 401 and 403 as "re-pair needed".

### Phase 1: one owner for time and day state

- **`Clock`**: the only code that touches `M5.Rtc`, `time()`, NTP, and timezone. Exposes `now()`, `today()` (a `YYYYMMDD` date key in the family's timezone), `isTrusted()`, and `sync()`.
- **`DayState`**: one struct holding the date key, allowance, unlimited flag, consumed seconds, running session start, and when the allowance was last fetched. Saved to NVS as a single record with a version. It replaces the eight deep-sleep globals, the three stored weekday values, and the screen-time fields in `AppState`. Deep sleep and cold boot then restore through the same path.
- Day identity becomes the date key, which fixes D4. The timezone comes from the server (D5, see Phase 3).
- Delete `SyncManager`, `SessionSnapshot`, and the unused `AppState` fields.

### Phase 2: event-driven core and background sync

```
 buttons ─┐                       ┌─> Screens (render state, emit intents)
 1s tick ─┼─> event queue ─> App ─┼─> PowerManager (sleep decision)
 sync    ─┘     (main loop)       └─> SyncService ── jobs ──> network task
 results                                      <── results ──┘
```

- **App controller** (main loop): owns `DayState` and all decisions. Handles events such as `Button`, `Tick`, `ClockSynced`, `AllowanceUpdated`, `SyncFailed`, `DayChanged`, `TimerExpired`, `GrantResolved`, `BatteryLow`.
- **`SyncService`**: a queue of jobs (sync clock, fetch allowance, push session, poll grant, poll pairing) with retry and backoff. Jobs run on one FreeRTOS network task so WiFi and HTTPS never block buttons or the timer. The task touches no app state. It receives a request struct and returns a result struct.
- **Session outbox**: finished sessions are stored in NVS until the server confirms them (D8, D9). Requires an idempotency key on the server (Phase 3).
- **`PowerManager`**: the single place that decides to sleep. Other parts register a reason to stay awake with a deadline. It disconnects WiFi and persists `DayState` before sleeping.
- **Screens become views.** No network calls or day logic in `onEnter()`. Sync problems appear as a status indicator (offline, stale allowance, clock not set) with background retry. Modal dialogs are kept for real decisions only.
- A pending more-time request is stored in `DayState`, so polling resumes after sleep (D6).

Cost and risk: Phase 2 touches most files and adds a second task, so it needs care around shared data. Keeping all state on the main loop and passing plain structs through queues limits that risk. It can be done incrementally: `SyncService` first with jobs still run inline, then moved to the task.

### Phase 3: server changes

| Change | Why |
|---|---|
| Family timezone setting, returned to the device | Correct local day boundary (D5). |
| `today` resolved in the family timezone, and the response `date` checked by the device | The device no longer needs to supply the date. |
| Server time in API responses | Clock fallback and sanity check (B1). |
| Reject far-off dates on `on-date` | Guard for old firmware (B1). |
| Idempotency key on `POST session` | Safe retries from the outbox (D8). |
| Return minutes used today with the allowance | Device can reconcile consumed time after a reset (D8). |

### Testing

- Move `Clock`, `DayState`, `ScreenTimer`, and `reconcileDay()` to code with no M5 dependencies and add a PlatformIO `native` test environment.
- Unit cases: clock in the past, clock in the future, same weekday one week later, midnight while awake, midnight while asleep with a running session, sync that moves the clock during a session, offline on a new day.
- Device checklist: full battery drain and recharge, WiFi off at boot, WiFi drops mid-request, dialog left on screen for 5 minutes, power-off during a session, more-time request across a sleep.

---

## 6. Decisions needed

1. **Offline on a new day.** Recommended: cache the weekly base schedule on each successful sync and use the cached value for that weekday, marked as stale. The alternative is to block the timer until WiFi returns.
2. **Clock untrusted and offline.** Recommended: block starting the timer and show "Needs WiFi". The alternative is to allow use against the last known allowance, which risks granting or denying time on the wrong day.
3. **Timezone.** Recommended: a family timezone set in the web app. A fixed `Europe/London` in the firmware is a cheaper stopgap.
4. **Background network task (Phase 2).** Recommended. Without it, the device still freezes for up to 20 seconds per failed network call.
5. **Scope.** Phase 0 alone fixes the reported bugs. Phases 1 and 2 are the B3 work and can be scheduled separately.

---

## 7. Implementation status

### Decisions taken (section 6)

1. Offline on a new day: use the cached weekly schedule, marked as stale. **Done.**
2. Clock untrusted and offline: block the timer and show "Needs WiFi". **Done.**
3. Timezone: fixed `Europe/London` in the firmware (`APP_TIMEZONE` in `config.h`). No server changes.
4. Background network task: **Done.**
5. Scope: Phases 0, 1 and 2. Phase 3 (server) not done.

### What was verified, and how

| Check | Result |
|---|---|
| Firmware builds (`pio run`) | Passes |
| Host unit tests (`pio test -e native`), 33 cases covering clock rules, day changes, timer, outbox, sleep policy | Pass |
| Anything on a real device | **Not done** |

WiFi, TLS, NTP, the clock chip, deep sleep, the display, the buttons, NVS and the behaviour of the two tasks together have not been exercised at all.

### Differences from the plan above

- **Server changes are limited to sessions** (see "Sessions in progress" below). Used time is still not read back from the server, the timezone is still fixed in the firmware, and the server still accepts requests for any date. The device now checks that the allowance it receives is for the date it asked for.
- **B1 item 4 (rebase a running session after a clock jump) was not needed.** A session cannot start while the clock is untrusted, so every stored timestamp comes from a trusted clock.
- **B2 item 3 ("Try Again" and "Later" dialog) was replaced** by the Phase 2 design: no dialog at all. Failures show in the status line and retry in the background. "Refresh" in the menu forces a retry.
- **D1, D2**: the test shortcut and all mock data were deleted, not put behind a build flag.
- **D11**: a rejected API key shows "Not linked - use Parent Menu to re-pair". The device does not wipe itself.
- **D12 (TLS certificate checking)**: unchanged.
- **D14 (low battery)**: a warning is shown at 10% or below. There is no automatic power-off. State is saved on every change, so nothing is lost at brown-out.
- **"More time" requests**: polled every 10 s for 5 minutes (device stays awake), then once per wake until the day ends. A new request can be made once the 5 minutes have passed.
- **PlatformIO platform pinned** to `espressif32@6.4.0`. The unpinned setting resolved to a newer platform on this machine that has no matching board definition, so the project did not build.

### Sessions in progress (added after the plan)

The parent can now see a session while it is running.

- **Device:** 5 seconds after a session starts (the point where it can no longer be cancelled as a mistake) the device reports it as `active`. When it ends, the finished session is reported as `completed` through the outbox, as before. If the `active` report cannot be sent before the device sleeps, it is sent on the next wake while the session is still running.
- **Server:** `POST .../session` accepts an optional `status` and now updates the record with the same child and start time instead of always creating one. A completed record is final. This also makes retried uploads safe.
- **Web app:** a session in progress counts up to the current time in the totals and is marked "In progress" on the sessions page, which refreshes every 30 seconds for today.
- **Nothing relies on the `active` report.** A session that only ever arrives as `completed` is recorded as before. An `active` session that never completes is estimated (capped at the remaining allowance, the next session's start, or 24 hours) and marked "Estimated".

**Deploy the server before flashing this firmware.** The old server ignores `status` and creates a new record for every report, so each session would appear twice.

### One-time effect of upgrading

Today's state now lives in a new storage record. On the first boot after flashing, today's used time and cached allowance from the old firmware are not carried over: the allowance is fetched again and used time starts from zero for that day. Pairing and the selected child are kept.

### Device test checklist

Watch the serial monitor. Key log prefixes: `[Clock]`, `[Day]`, `[Sync]`, `[App]`, `[WiFi]`, `[Api]`.

| # | Test | Expected |
|---|---|---|
| 1 | Flash and boot with WiFi available | `[Clock] ... trusted`. Main screen appears at once, allowance arrives within a few seconds, no status line. |
| 2 | **B1**: drain the battery fully (or leave it off charge until dead), recharge, boot | `[Clock] ... voltageLow=1 -> NOT trusted`, status line "Needs WiFi to set the clock", then `[Clock] Clock is now trusted`, `[Day] New day` if the date changed, correct date and allowance. No manual steps. |
| 3 | Same as 2 but with WiFi off | Status line stays, "Date not set" shown, timer refuses to start with a "Needs WiFi" message, device sleeps after 90 s. Recovers on the next wake with WiFi. |
| 4 | **B2**: with WiFi off, wake the device and leave it | Sleeps after about 90 s whatever is on screen (status line, dialog or open menu). |
| 5 | Start the timer with under 5 minutes used, press A, leave the "Warning" dialog up | Device still sleeps (if more than 10 minutes remain). On wake the timer is still running. |
| 6 | Start timer, let the device sleep, wake it | Timer still running with the right remaining time. |
| 7 | Start timer, hold power to switch off, switch on | The session was counted: remaining time is lower, and the session appears on the server. |
| 8 | Stop a session with WiFi off, then wake later with WiFi on | `[App] Session queued for upload`, later `[Sync] Result job=4 error=0`. Session appears on the server once. |
| 9 | New day with WiFi off | Status line "Offline - using saved allowance", timer usable with the usual allowance for that weekday. |
| 10 | Leave the device asleep past midnight, wake it | `[Day] New day`, used time zero, today's allowance fetched. |
| 11 | "Ask for more time", approve on the phone within 5 minutes | "Request sent!", status line "Asked for more time...", then a beep, "+N min!" and the new remaining time. |
| 12 | "Ask for more time", let the device sleep, approve later, wake | New allowance appears a few seconds after waking. |
| 13 | Parent Menu > Wipe & Reset, then pair again | QR code appears. Pressing A while the code is shown does nothing. Pairing completes by itself. |
| 14 | Pairing screen with WiFi off | "Could not connect to WiFi", A retries. |
| 15 | Buttons while a network request is running (for example right after Refresh with WiFi off) | Buttons and the timer respond immediately. |
| 17 | Start the timer and watch the sessions page for today | Within about 30 seconds the session appears as "In progress" and its duration keeps growing. `[Sync] Result job=4 error=0` on the device a few seconds after starting. |
| 18 | Stop that session | One row for the session, no longer in progress, with the final duration. Not two rows. |
| 19 | Start and stop within 5 seconds ("Cancelled") | Nothing appears on the server. |
| 20 | Start the timer with WiFi off, stop it later with WiFi on | The session appears once, as completed. |
| 16 | "Sleep now" with the timer running and under 10 minutes left | "Cannot Sleep" dialog, dismissed with A. Auto-sleep still works afterwards once the timer is stopped. |

If test 2 logs `voltageLow=1` on a normal boot (no drain), tell me: it would mean the clock chip's flag is not reliable on this hardware and that check should be removed.
