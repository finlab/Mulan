unit std_datetime_c;

use cstd.stdio;
use cstd.defs;
use std.datetime;
use std.datetime.c;

int main() {
    // --- time_t <-> Timestamp ---
    Timestamp epoch = from_time_t(0);
    if epoch.unix_microseconds() != 0 { return 1; }
    if to_time_t(epoch) != 0 { return 2; }
    Timestamp t = Timestamp.from_unix_microseconds(1500000);
    if to_time_t(t) != 1 { return 3; }
    if from_time_t(12).unix_microseconds() != 12000000 { return 4; }
    // to_time_t floors toward negative infinity for negative timestamps.
    if to_time_t(Timestamp.from_unix_microseconds(-1)) != -1 { return 5; }
    if to_time_t(Timestamp.from_unix_microseconds(-1000001)) != -2 { return 6; }
    if from_time_t(-2).unix_microseconds() != -2000000 { return 7; }

    bool threw = false;
    // SAFETY: deliberate out-of-range time_t probe.
    unsafe {
        try {
            Timestamp big = from_time_t(9223372036854775807);
            if big.unix_microseconds() == 0 { return 8; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 9; }

    // --- struct tm -> DateTime ---
    tm src = tm();
    src.tm_year = 126; // 2026
    src.tm_mon = 11;   // December
    src.tm_mday = 22;
    src.tm_hour = 10;
    src.tm_min = 30;
    src.tm_sec = 45;
    src.tm_wday = 99;
    src.tm_yday = 99;
    src.tm_isdst = 1;
    DateTime dt = from_tm(src);
    if dt.to_iso8601() != "2026-12-22T10:30:45" { return 10; }
    if dt.weekday() != Weekday.Tuesday { return 11; }
    if dt.day_of_year() != 356 { return 12; }

    // Invalid field values are rejected, not normalized.
    threw = false;
    // SAFETY: deliberate invalid-tm probe.
    unsafe {
        try {
            tm bad = tm();
            bad.tm_year = 126; bad.tm_mon = 12; bad.tm_mday = 1;
            DateTime ignored = from_tm(bad);
            if ignored.year() == 0 { return 13; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 14; }

    threw = false;
    // SAFETY: deliberate leap-second probe (tm_sec == 60 is rejected).
    unsafe {
        try {
            tm bad = tm();
            bad.tm_year = 126; bad.tm_mon = 0; bad.tm_mday = 1; bad.tm_sec = 60;
            DateTime ignored = from_tm(bad);
            if ignored.year() == 0 { return 15; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 16; }

    threw = false;
    // SAFETY: deliberate impossible-date probe.
    unsafe {
        try {
            tm bad = tm();
            bad.tm_year = 123; bad.tm_mon = 1; bad.tm_mday = 29; // 2023-02-29
            DateTime ignored = from_tm(bad);
            if ignored.year() == 0 { return 17; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 18; }

    threw = false;
    // SAFETY: deliberate out-of-range tm_year probe.
    unsafe {
        try {
            tm bad = tm();
            bad.tm_year = 2147483647; bad.tm_mon = 0; bad.tm_mday = 1;
            DateTime ignored = from_tm(bad);
            if ignored.year() == 0 { return 19; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 20; }

    // --- DateTime -> struct tm ---
    tm out = to_tm(dt);
    if out.tm_year != 126 or out.tm_mon != 11 or out.tm_mday != 22 { return 21; }
    if out.tm_hour != 10 or out.tm_min != 30 or out.tm_sec != 45 { return 22; }
    if out.tm_wday != 2 or out.tm_yday != 355 { return 23; }
    if out.tm_isdst != -1 { return 24; }

    // Sunday maps to C wday 0.
    DateTime sunday = DateTime.from_ymd_hms(2026, 12, 27, 0, 0, 0);
    if sunday.weekday() != Weekday.Sunday { return 25; }
    if to_tm(sunday).tm_wday != 0 { return 26; }

    // Microseconds are dropped by tm (second resolution only).
    DateTime sub = DateTime.from_ymd_hms(2026, 12, 22, 10, 30, 45, 999999);
    if to_tm(sub).tm_sec != 45 { return 27; }

    // Round trip through tm keeps the second-resolution fields.
    tm round_trip = to_tm(dt);
    DateTime again = from_tm(round_trip);
    if again.to_iso8601() != "2026-12-22T10:30:45" { return 28; }

    // SAFETY: stdout only via C stdio.
    unsafe { puts(c"datetime c bridge ok"); }
    return 0;
}
