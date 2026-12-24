unit std_datetime_edge;

use cstd.stdio;
use std.datetime;
use std.time;

int main() {
    // A whole-minute offset renders; a sub-minute offset is outside the text subset.
    Timestamp epoch = Timestamp();
    if epoch.to_iso8601(UtcOffset.from_seconds(60)) != "1970-01-01T00:01:00+00:01" { return 1; }
    if epoch.to_iso8601(UtcOffset.from_seconds(-60)) != "1969-12-31T23:59:00-00:01" { return 2; }

    bool threw = false;
    // SAFETY: deliberate sub-minute offset formatting probe.
    unsafe {
        try {
            String bad = epoch.to_iso8601(UtcOffset.from_seconds(1));
            if bad.length() == 0 { return 3; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 4; }

    // Boundary checks on the i64 microsecond types.
    Timestamp tmax = Timestamp.from_unix_microseconds(9223372036854775807);
    Timestamp tmin = Timestamp.from_unix_microseconds(-9223372036854775807 - 1);
    if not (tmin < tmax) { return 5; }
    if tmax.to_iso8601().length() == 0 { return 6; }
    if tmin.to_iso8601().length() == 0 { return 7; }

    threw = false;
    // SAFETY: deliberate Timestamp + Duration overflow probe.
    unsafe {
        try {
            Timestamp bad = tmax + Duration.from_nanoseconds(1000);
            if bad.unix_microseconds() == 0 { return 8; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 9; }

    threw = false;
    // SAFETY: deliberate Timestamp - Timestamp Duration overflow probe.
    unsafe {
        try {
            Duration bad = tmax - tmin;
            if bad.as_nanoseconds() == 0 { return 10; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 11; }

    // Negative i64 edge: the day's 00:00 lies below INT64_MIN, but instants from
    // INT64_MIN onward (the last ~5h of that civil day) fit and must round-trip.
    Timestamp tmin_i64 = Timestamp.from_unix_microseconds(-9223372036854775807 - 1);
    DateTime dtmin = tmin_i64.to_utc_datetime();
    if DateTime(dtmin.date(), dtmin.time()) != dtmin { return 12; }
    if DateTime.from_ymd_hms(dtmin.year(), dtmin.month(), dtmin.day(),
                             dtmin.hour(), dtmin.minute(), dtmin.second(),
                             dtmin.microsecond()) != dtmin { return 13; }
    if dtmin.add_days(0) != dtmin { return 14; }
    if Timestamp.parse(tmin_i64.to_iso8601()).unwrap() != tmin_i64 { return 15; }
    if DateTime.parse(dtmin.to_iso8601()).unwrap() != dtmin { return 16; }

    DateTime dtmax = tmax.to_utc_datetime();
    if DateTime(dtmax.date(), dtmax.time()) != dtmax { return 17; }
    if DateTime.from_ymd_hms(dtmax.year(), dtmax.month(), dtmax.day(),
                             dtmax.hour(), dtmax.minute(), dtmax.second(),
                             dtmax.microsecond()) != dtmax { return 18; }
    if Timestamp.parse(tmax.to_iso8601()).unwrap() != tmax { return 19; }
    if DateTime.parse(dtmax.to_iso8601()).unwrap() != dtmax { return 20; }

    NanoTimestamp nmin = NanoTimestamp.from_unix_nanoseconds(-9223372036854775807 - 1);
    if NanoTimestamp.parse(nmin.to_iso8601()).unwrap() != nmin { return 21; }
    NanoTimestamp nmax = NanoTimestamp.from_unix_nanoseconds(9223372036854775807);
    if NanoTimestamp.parse(nmax.to_iso8601()).unwrap() != nmax { return 22; }

    // Date extremes of the int32 epoch-day representation.
    Date dmin32 = Date.from_epoch_days(-2147483648);
    Date dmax32 = Date.from_epoch_days(2147483647);
    if Date.from_ymd(dmin32.year(), dmin32.month(), dmin32.day()) != dmin32 { return 23; }
    if Date.from_ymd(dmax32.year(), dmax32.month(), dmax32.day()) != dmax32 { return 24; }
    if Date.parse(dmin32.to_iso8601()).unwrap() != dmin32 { return 25; }
    if Date.parse(dmax32.to_iso8601()).unwrap() != dmax32 { return 26; }
    if dmin32.add_days(0) != dmin32 or dmax32.add_days(0) != dmax32 { return 27; }
    if dmin32.add_days(1) != Date.from_epoch_days(-2147483647) { return 28; }
    if dmax32.add_days(-1) != Date.from_epoch_days(2147483646) { return 29; }

    // SAFETY: stdout only via C stdio.
    unsafe { puts(c"datetime edge ok"); }
    return 0;
}
