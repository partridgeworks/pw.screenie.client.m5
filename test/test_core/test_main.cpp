/**
 * Host unit tests for the hardware-independent core.
 * Run with:  pio test -e native
 */
#include <unity.h>
#include <string.h>

#include "core_time.h"
#include "screen_timer.h"
#include "day_state.h"
#include "outbox.h"
#include "power_policy.h"

static time_t g_now = 0;
static time_t fakeNow() { return g_now; }

static time_t utc(int y, int mo, int d, int h = 0, int mi = 0, int s = 0) {
    return (time_t)core::utcToEpoch(y, mo, d, h, mi, s);
}

void setUp() {
    core::applyTimezone(core::TZ_EUROPE_LONDON);
    core::setNowFn(fakeNow);
    g_now = utc(2026, 12, 14, 10, 0, 0);  // Monday
}

void tearDown() {}

// ---------------------------------------------------------------------------
// Clock rules
// ---------------------------------------------------------------------------

static const time_t MIN_VALID = 1767225600;  // 2026-01-01

void test_clock_reset_to_2000_is_untrusted_and_sync_is_due() {
    // The B1 case: clock chip restarted in the past, last sync is recent.
    time_t bogus = utc(2000, 1, 1, 0, 5, 0);
    int64_t lastSync = utc(2026, 12, 10);
    bool trusted = core::isClockTrusted(bogus, MIN_VALID, lastSync, false);
    TEST_ASSERT_FALSE(trusted);
    TEST_ASSERT_TRUE(core::isClockSyncDue(bogus, lastSync, 72 * 3600, trusted));
}

void test_clock_voltage_low_flag_is_untrusted() {
    TEST_ASSERT_FALSE(core::isClockTrusted(g_now, MIN_VALID, g_now - 3600, true));
}

void test_clock_before_last_sync_is_untrusted() {
    TEST_ASSERT_FALSE(core::isClockTrusted(g_now, MIN_VALID, g_now + 86400, false));
}

void test_clock_never_synced_is_untrusted() {
    TEST_ASSERT_FALSE(core::isClockTrusted(g_now, MIN_VALID, 0, false));
}

void test_clock_good_is_trusted_and_sync_follows_interval() {
    int64_t lastSync = g_now - 3600;
    TEST_ASSERT_TRUE(core::isClockTrusted(g_now, MIN_VALID, lastSync, false));
    TEST_ASSERT_FALSE(core::isClockSyncDue(g_now, lastSync, 72 * 3600, true));
    TEST_ASSERT_TRUE(core::isClockSyncDue(g_now, g_now - 73 * 3600, 72 * 3600, true));
}

void test_date_key_uses_uk_local_time() {
    // 23:30 UTC on 30 June is 00:30 BST on 1 July.
    TEST_ASSERT_EQUAL_UINT32(20260701, core::dateKey(utc(2026, 6, 30, 23, 30, 0)));
    // In winter, UTC and UK time agree.
    TEST_ASSERT_EQUAL_UINT32(20261213, core::dateKey(utc(2026, 12, 13, 23, 30, 0)));
    TEST_ASSERT_EQUAL_UINT8(0, core::weekday(utc(2026, 12, 13, 12, 0, 0)));  // Sunday
    TEST_ASSERT_EQUAL_UINT8(3, core::weekday(utc(2026, 6, 30, 23, 30, 0)));  // Wed 1 July, local
}

void test_format_date_key() {
    char buffer[16];
    core::formatDateKey(20260105, buffer, sizeof(buffer));
    TEST_ASSERT_EQUAL_STRING("2026-01-05", buffer);
}

void test_parse_http_date() {
    TEST_ASSERT_EQUAL_INT64(utc(2026, 12, 13, 10, 0, 0),
                            core::parseHttpDate("Sun, 13 Dec 2026 10:00:00 GMT"));
    TEST_ASSERT_EQUAL_INT64(0, core::parseHttpDate("garbage"));
    TEST_ASSERT_EQUAL_INT64(0, core::parseHttpDate(""));
    TEST_ASSERT_EQUAL_INT64(0, core::parseHttpDate(nullptr));
    TEST_ASSERT_EQUAL_INT64(0, core::parseHttpDate("Sun, 13 Xyz 2026 10:00:00 GMT"));
}

void test_utc_to_epoch_known_values() {
    TEST_ASSERT_EQUAL_INT64(0, core::utcToEpoch(1970, 1, 1, 0, 0, 0));
    TEST_ASSERT_EQUAL_INT64(946684800, core::utcToEpoch(2000, 1, 1, 0, 0, 0));
    TEST_ASSERT_EQUAL_INT64(1709164800, core::utcToEpoch(2024, 2, 29, 0, 0, 0));
}

// ---------------------------------------------------------------------------
// Timer
// ---------------------------------------------------------------------------

void test_timer_counts_and_expires() {
    ScreenTimer timer;
    timer.begin(600, 0);
    TEST_ASSERT_TRUE(timer.start());
    g_now += 300;
    TEST_ASSERT_EQUAL_UINT32(300, timer.calculateRemainingSeconds());
    g_now += 301;
    timer.update();
    TEST_ASSERT_TRUE(timer.isExpired());
    TEST_ASSERT_EQUAL_UINT32(0, timer.calculateRemainingSeconds());
    TEST_ASSERT_FALSE(timer.start());
}

void test_timer_zero_allowance_is_applied() {
    ScreenTimer timer;
    timer.begin(600, 0);
    timer.setAllowance(0);
    TEST_ASSERT_TRUE(timer.isExpired());
    TEST_ASSERT_FALSE(timer.start());
}

void test_timer_minimum_session() {
    ScreenTimer timer;
    timer.begin(3600, 0);
    timer.start();
    g_now += 60;
    TEST_ASSERT_EQUAL_UINT32(60, timer.stop(300));
    TEST_ASSERT_EQUAL_UINT32(300, timer.getCompletedSessionsSeconds());
}

// ---------------------------------------------------------------------------
// Day state
// ---------------------------------------------------------------------------

static void makeDay(DayManager& day, uint32_t minutes) {
    day.reset();
    day.reconcile(g_now);
    day.applyServerAllowance(minutes, false, g_now);
}

void test_day_first_run_has_no_allowance_until_server_answers() {
    ScreenTimer timer;
    DayManager day(timer);
    ReconcileResult r = day.reconcile(g_now);
    TEST_ASSERT_TRUE(r.dayChanged);
    TEST_ASSERT_FALSE(day.allowanceKnown());
    TEST_ASSERT_FALSE(timer.start());

    day.applyServerAllowance(60, false, g_now);
    TEST_ASSERT_TRUE(day.allowanceKnown());
    TEST_ASSERT_FALSE(day.allowanceStale());
    TEST_ASSERT_EQUAL_UINT32(3600, timer.calculateRemainingSeconds());
}

void test_day_same_day_keeps_consumed_time() {
    ScreenTimer timer;
    DayManager day(timer);
    makeDay(day, 60);
    timer.start();
    g_now += 600;
    timer.stop();

    g_now += 3600;
    ReconcileResult r = day.reconcile(g_now);
    TEST_ASSERT_FALSE(r.dayChanged);
    TEST_ASSERT_EQUAL_UINT32(600, day.record().consumedSeconds);
}

void test_day_change_resets_and_uses_cached_schedule_as_stale() {
    ScreenTimer timer;
    DayManager day(timer);
    makeDay(day, 60);
    int16_t week[7] = {120, 30, 45, 45, 45, 45, 90};  // Sun..Sat
    day.applyWeekSchedule(week);
    timer.start();
    g_now += 600;
    timer.stop();

    g_now = utc(2026, 12, 15, 8, 0, 0);  // Tuesday
    ReconcileResult r = day.reconcile(g_now);
    TEST_ASSERT_TRUE(r.dayChanged);
    TEST_ASSERT_FALSE(r.closed.valid);
    TEST_ASSERT_EQUAL_UINT32(0, day.record().consumedSeconds);
    TEST_ASSERT_TRUE(day.allowanceKnown());
    TEST_ASSERT_TRUE(day.allowanceStale());
    TEST_ASSERT_EQUAL_UINT32(45 * 60, timer.calculateRemainingSeconds());
}

void test_day_same_weekday_one_week_later_is_a_new_day() {
    // The old firmware compared weekday numbers and missed this.
    ScreenTimer timer;
    DayManager day(timer);
    makeDay(day, 60);
    timer.start();
    g_now += 600;
    timer.stop();

    g_now += 7 * 86400;
    ReconcileResult r = day.reconcile(g_now);
    TEST_ASSERT_TRUE(r.dayChanged);
    TEST_ASSERT_EQUAL_UINT32(0, day.record().consumedSeconds);
}

void test_day_change_closes_running_session_capped_at_old_allowance() {
    ScreenTimer timer;
    DayManager day(timer);
    g_now = utc(2026, 12, 14, 23, 0, 0);
    makeDay(day, 30);  // 1800 s
    timer.start();
    int64_t start = g_now;

    g_now = utc(2026, 12, 15, 7, 0, 0);  // 8 hours later, next day
    ReconcileResult r = day.reconcile(g_now);
    TEST_ASSERT_TRUE(r.dayChanged);
    TEST_ASSERT_TRUE(r.closed.valid);
    TEST_ASSERT_EQUAL_INT64(start, r.closed.start);
    TEST_ASSERT_EQUAL_UINT32(1800, r.closed.durationSeconds);
    TEST_ASSERT_FALSE(timer.isRunning());
}

void test_day_record_round_trip_resumes_running_session() {
    ScreenTimer timer;
    DayManager day(timer);
    makeDay(day, 60);
    timer.start();
    g_now += 120;
    DayRecord saved = day.record();
    TEST_ASSERT_TRUE(saved.sessionStart > 0);

    // Simulate a reboot 5 minutes later.
    g_now += 300;
    ScreenTimer timer2;
    DayManager day2(timer2);
    TEST_ASSERT_TRUE(day2.load(saved));
    TEST_ASSERT_FALSE(timer2.isRunning());  // held until the date is confirmed
    ReconcileResult r = day2.reconcile(g_now);
    TEST_ASSERT_FALSE(r.dayChanged);
    TEST_ASSERT_TRUE(timer2.isRunning());
    TEST_ASSERT_EQUAL_UINT32(3600 - 420, timer2.calculateRemainingSeconds());
}

void test_day_session_that_expired_while_away_is_reported() {
    ScreenTimer timer;
    DayManager day(timer);
    makeDay(day, 10);  // 600 s
    timer.start();
    int64_t start = g_now;
    DayRecord saved = day.record();

    g_now += 2 * 3600;  // same day, well past the allowance
    ScreenTimer timer2;
    DayManager day2(timer2);
    day2.load(saved);
    ReconcileResult r = day2.reconcile(g_now);
    TEST_ASSERT_TRUE(r.expiredWhileAway);
    TEST_ASSERT_TRUE(r.closed.valid);
    TEST_ASSERT_EQUAL_INT64(start, r.closed.start);
    TEST_ASSERT_EQUAL_UINT32(600, r.closed.durationSeconds);
    TEST_ASSERT_TRUE(timer2.isExpired());
}

void test_day_load_with_untrusted_clock_does_not_touch_session() {
    // After a battery drain the record is loaded while the clock says 2000.
    ScreenTimer timer;
    DayManager day(timer);
    makeDay(day, 60);
    timer.start();
    g_now += 60;
    DayRecord saved = day.record();

    time_t realNow = g_now + 600;
    g_now = utc(2000, 1, 1, 0, 1, 0);
    ScreenTimer timer2;
    DayManager day2(timer2);
    day2.load(saved);
    TEST_ASSERT_FALSE(timer2.isRunning());
    TEST_ASSERT_EQUAL_INT64(saved.sessionStart, day2.record().sessionStart);

    // Clock is corrected, then reconcile runs.
    g_now = realNow;
    ReconcileResult r = day2.reconcile(g_now);
    TEST_ASSERT_FALSE(r.dayChanged);
    TEST_ASSERT_TRUE(timer2.isRunning());
    TEST_ASSERT_EQUAL_UINT32(3600 - 660, timer2.calculateRemainingSeconds());
}

void test_day_rejects_bad_record() {
    ScreenTimer timer;
    DayManager day(timer);
    DayRecord bad;
    memset(&bad, 0xFF, sizeof(bad));
    TEST_ASSERT_FALSE(day.load(bad));
    TEST_ASSERT_EQUAL_UINT32(0, day.dateKey());
    TEST_ASSERT_FALSE(day.allowanceKnown());
}

void test_day_unlimited_schedule_and_server() {
    ScreenTimer timer;
    DayManager day(timer);
    makeDay(day, 60);
    int16_t week[7] = {WEEK_MINUTES_UNLIMITED, 30, WEEK_MINUTES_UNLIMITED, 45, 45, 45, 90};
    day.applyWeekSchedule(week);
    TEST_ASSERT_TRUE(day.weekScheduleComplete());

    g_now = utc(2026, 12, 15, 8, 0, 0);  // Tuesday -> unlimited
    day.reconcile(g_now);
    TEST_ASSERT_TRUE(day.unlimited());
    TEST_ASSERT_TRUE(day.allowanceStale());

    day.applyServerAllowance(20, false, g_now);
    TEST_ASSERT_FALSE(day.unlimited());
    TEST_ASSERT_EQUAL_UINT32(1200, timer.calculateRemainingSeconds());
}

void test_day_server_allowance_change_keeps_consumed_and_running_session() {
    ScreenTimer timer;
    DayManager day(timer);
    makeDay(day, 60);
    timer.start();
    g_now += 600;
    ClosedSession closed = day.applyServerAllowance(75, false, g_now);  // +15 granted
    TEST_ASSERT_FALSE(closed.valid);
    TEST_ASSERT_TRUE(timer.isRunning());
    TEST_ASSERT_EQUAL_UINT32(75 * 60 - 600, timer.calculateRemainingSeconds());
}

void test_day_pending_grant_cleared_on_new_day() {
    ScreenTimer timer;
    DayManager day(timer);
    makeDay(day, 60);
    day.setPendingGrant("abc123", g_now);
    TEST_ASSERT_TRUE(day.hasPendingGrant());
    g_now += 86400;
    day.reconcile(g_now);
    TEST_ASSERT_FALSE(day.hasPendingGrant());
}

void test_day_reset_consumed() {
    ScreenTimer timer;
    DayManager day(timer);
    makeDay(day, 60);
    timer.start();
    g_now += 600;
    timer.stop();
    day.resetConsumed();
    TEST_ASSERT_EQUAL_UINT32(3600, timer.calculateRemainingSeconds());
}

void test_announce_only_after_threshold_and_only_once() {
    ScreenTimer timer;
    DayManager day(timer);
    makeDay(day, 60);
    TEST_ASSERT_FALSE(day.sessionNeedsAnnouncing(g_now, 5));  // not running

    timer.start();
    int64_t start = g_now;
    g_now += 4;
    TEST_ASSERT_FALSE(day.sessionNeedsAnnouncing(g_now, 5));  // could still be cancelled
    g_now += 1;
    TEST_ASSERT_TRUE(day.sessionNeedsAnnouncing(g_now, 5));

    day.markSessionAnnounced(start);
    g_now += 600;
    TEST_ASSERT_FALSE(day.sessionNeedsAnnouncing(g_now, 5));  // already told
}

void test_announce_again_for_the_next_session() {
    ScreenTimer timer;
    DayManager day(timer);
    makeDay(day, 60);
    timer.start();
    day.markSessionAnnounced(g_now);
    g_now += 400;
    timer.stop();
    TEST_ASSERT_FALSE(day.sessionNeedsAnnouncing(g_now, 5));  // stopped

    g_now += 100;
    timer.start();
    g_now += 10;
    TEST_ASSERT_TRUE(day.sessionNeedsAnnouncing(g_now, 5));   // new session, new start time
}

void test_announce_state_survives_reboot() {
    ScreenTimer timer;
    DayManager day(timer);
    makeDay(day, 60);
    timer.start();
    int64_t start = g_now;
    g_now += 30;

    // Went to sleep before the announcement was sent.
    DayRecord unsent = day.record();
    g_now += 600;
    ScreenTimer timer2;
    DayManager day2(timer2);
    day2.load(unsent);
    TEST_ASSERT_FALSE(day2.sessionNeedsAnnouncing(g_now, 5));  // session not resumed yet
    day2.reconcile(g_now);
    TEST_ASSERT_TRUE(day2.sessionNeedsAnnouncing(g_now, 5));   // sent on this wake instead

    // Announced, then slept.
    day2.markSessionAnnounced(start);
    DayRecord sent = day2.record();
    ScreenTimer timer3;
    DayManager day3(timer3);
    day3.load(sent);
    day3.reconcile(g_now);
    TEST_ASSERT_FALSE(day3.sessionNeedsAnnouncing(g_now, 5));
}

// ---------------------------------------------------------------------------
// Outbox
// ---------------------------------------------------------------------------

void test_outbox_fifo_and_overflow() {
    Outbox box;
    box.clear();
    TEST_ASSERT_TRUE(box.isValid());
    TEST_ASSERT_TRUE(box.isEmpty());

    for (int i = 1; i <= OUTBOX_CAPACITY + 2; i++) {
        box.push(1000 + i, 60, "child");
    }
    TEST_ASSERT_EQUAL_UINT8(OUTBOX_CAPACITY, box.count);
    TEST_ASSERT_EQUAL_INT64(1003, box.front()->start);  // two oldest dropped
    box.pop();
    TEST_ASSERT_EQUAL_INT64(1004, box.front()->start);
}

void test_outbox_ignores_invalid_entries() {
    Outbox box;
    box.clear();
    box.push(0, 60, "child");
    box.push(1000, 0, "child");
    box.push(1000, 60, "");
    TEST_ASSERT_TRUE(box.isEmpty());
    TEST_ASSERT_NULL(box.front());
}

// ---------------------------------------------------------------------------
// Power policy
// ---------------------------------------------------------------------------

void test_power_sleeps_after_inactivity() {
    PowerPolicy policy(90000, 600);
    policy.activity(1000);
    TEST_ASSERT_FALSE(policy.shouldAutoSleep(50000, false, 0));
    TEST_ASSERT_TRUE(policy.shouldAutoSleep(91000, false, 0));
}

void test_power_timer_near_expiry_blocks_sleep() {
    PowerPolicy policy(90000, 600);
    policy.activity(0);
    TEST_ASSERT_FALSE(policy.shouldAutoSleep(100000, true, 599));
    TEST_ASSERT_TRUE(policy.shouldAutoSleep(100000, true, 601));
    TEST_ASSERT_TRUE(policy.shouldAutoSleep(100000, false, 10));
}

void test_power_hold_expires_at_deadline() {
    PowerPolicy policy(90000, 600);
    policy.activity(0);
    policy.hold(AwakeReason::POLLING, 80000, 300000);
    TEST_ASSERT_FALSE(policy.shouldAutoSleep(100000, false, 0));
    TEST_ASSERT_FALSE(policy.shouldAutoSleep(379000, false, 0));
    TEST_ASSERT_TRUE(policy.shouldAutoSleep(381000, false, 0));  // deadline passed, never released
}

void test_power_release_allows_sleep() {
    PowerPolicy policy(90000, 600);
    policy.activity(0);
    policy.hold(AwakeReason::NETWORK_BUSY, 80000, 45000);
    TEST_ASSERT_FALSE(policy.shouldAutoSleep(95000, false, 0));
    policy.release(AwakeReason::NETWORK_BUSY);
    TEST_ASSERT_TRUE(policy.shouldAutoSleep(95000, false, 0));
}

void test_power_survives_millis_wrap() {
    PowerPolicy policy(90000, 600);
    uint32_t nearWrap = 0xFFFFFFFFu - 10000u;
    policy.activity(nearWrap);
    policy.hold(AwakeReason::POLLING, nearWrap, 30000);
    TEST_ASSERT_FALSE(policy.shouldAutoSleep(nearWrap + 20000u, false, 0));  // wrapped, still held
    TEST_ASSERT_TRUE(policy.shouldAutoSleep(nearWrap + 95000u, false, 0));
}

void test_backoff_grows_and_resets() {
    Backoff backoff;
    TEST_ASSERT_TRUE(backoff.ready(0));
    backoff.fail(1000);
    TEST_ASSERT_FALSE(backoff.ready(5999));
    TEST_ASSERT_TRUE(backoff.ready(6000));
    backoff.fail(6000);
    TEST_ASSERT_FALSE(backoff.ready(20999));
    TEST_ASSERT_TRUE(backoff.ready(21000));
    backoff.success();
    TEST_ASSERT_TRUE(backoff.ready(21001));
    TEST_ASSERT_EQUAL_UINT8(0, backoff.failures());
}

int main(int, char**) {
    UNITY_BEGIN();
    RUN_TEST(test_clock_reset_to_2000_is_untrusted_and_sync_is_due);
    RUN_TEST(test_clock_voltage_low_flag_is_untrusted);
    RUN_TEST(test_clock_before_last_sync_is_untrusted);
    RUN_TEST(test_clock_never_synced_is_untrusted);
    RUN_TEST(test_clock_good_is_trusted_and_sync_follows_interval);
    RUN_TEST(test_date_key_uses_uk_local_time);
    RUN_TEST(test_format_date_key);
    RUN_TEST(test_parse_http_date);
    RUN_TEST(test_utc_to_epoch_known_values);
    RUN_TEST(test_timer_counts_and_expires);
    RUN_TEST(test_timer_zero_allowance_is_applied);
    RUN_TEST(test_timer_minimum_session);
    RUN_TEST(test_day_first_run_has_no_allowance_until_server_answers);
    RUN_TEST(test_day_same_day_keeps_consumed_time);
    RUN_TEST(test_day_change_resets_and_uses_cached_schedule_as_stale);
    RUN_TEST(test_day_same_weekday_one_week_later_is_a_new_day);
    RUN_TEST(test_day_change_closes_running_session_capped_at_old_allowance);
    RUN_TEST(test_day_record_round_trip_resumes_running_session);
    RUN_TEST(test_day_session_that_expired_while_away_is_reported);
    RUN_TEST(test_day_load_with_untrusted_clock_does_not_touch_session);
    RUN_TEST(test_day_rejects_bad_record);
    RUN_TEST(test_day_unlimited_schedule_and_server);
    RUN_TEST(test_day_server_allowance_change_keeps_consumed_and_running_session);
    RUN_TEST(test_day_pending_grant_cleared_on_new_day);
    RUN_TEST(test_day_reset_consumed);
    RUN_TEST(test_announce_only_after_threshold_and_only_once);
    RUN_TEST(test_announce_again_for_the_next_session);
    RUN_TEST(test_announce_state_survives_reboot);
    RUN_TEST(test_outbox_fifo_and_overflow);
    RUN_TEST(test_outbox_ignores_invalid_entries);
    RUN_TEST(test_power_sleeps_after_inactivity);
    RUN_TEST(test_power_timer_near_expiry_blocks_sleep);
    RUN_TEST(test_power_hold_expires_at_deadline);
    RUN_TEST(test_power_release_allows_sleep);
    RUN_TEST(test_power_survives_millis_wrap);
    RUN_TEST(test_backoff_grows_and_resets);
    return UNITY_END();
}
