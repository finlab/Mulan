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
        } catch (DateTimeError e) {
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
        } catch (ArithmeticError e) {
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
        } catch (ArithmeticError e) {
            threw = true;
        }
    }
    if not threw { return 11; }

    // SAFETY: stdout only via C stdio.
    unsafe { puts(c"datetime edge ok"); }
    return 0;
}
