unit std_time;

use cstd.stdio;
use std.time;

int main() {
    Duration zero = Duration();
    if not zero.is_zero() or zero.is_negative() { return 1; }
    if zero.as_nanoseconds() != 0 { return 2; }

    Duration d = Duration.from_nanoseconds(1234567891);
    if d.as_nanoseconds() != 1234567891 { return 3; }
    if d.as_microseconds() != 1234567 { return 4; }
    if d.as_milliseconds() != 1234 { return 5; }
    if d.as_seconds() != 1 { return 6; }

    Duration neg = Duration.from_nanoseconds(-1234567891);
    if neg.as_microseconds() != -1234567 { return 7; }
    if neg.as_milliseconds() != -1234 { return 8; }
    if neg.as_seconds() != -1 { return 9; }
    if neg.is_zero() or not neg.is_negative() { return 10; }
    if Duration.from_nanoseconds(-999).as_microseconds() != 0 { return 11; }

    Duration a = Duration.from_seconds(2);
    Duration b = Duration.from_milliseconds(500);
    if (a + b).as_milliseconds() != 2500 { return 12; }
    if (a - b).as_milliseconds() != 1500 { return 13; }
    if (b * 3).as_milliseconds() != 1500 { return 14; }
    if (3 * b).as_milliseconds() != 1500 { return 15; }
    if (b * -2).as_milliseconds() != -1000 { return 16; }
    if not (a > b) or not (b < a) or not (a >= a) or not (a <= a) { return 17; }
    if a == b or not (a != b) { return 18; }

    if Duration.from_microseconds(1000000).as_seconds() != 1 { return 19; }

    // Every Duration arithmetic operation is checked in release too.
    Duration big = Duration.from_nanoseconds(9223372036854775807);
    bool caught = false;
    // SAFETY: deliberate overflow probe to exercise checked arithmetic.
    unsafe {
        try {
            Duration wrapped = big + Duration.from_nanoseconds(1);
            if wrapped.is_zero() { return 20; }
        } catch (ArithmeticException e) {
            caught = true;
        }
    }
    if not caught { return 21; }

    caught = false;
    // SAFETY: deliberate overflow probe to exercise checked arithmetic.
    unsafe {
        try {
            Duration wrapped = Duration.from_nanoseconds(-9223372036854775807 - 1) - Duration.from_nanoseconds(1);
            if wrapped.is_zero() { return 22; }
        } catch (ArithmeticException e) {
            caught = true;
        }
    }
    if not caught { return 23; }

    caught = false;
    // SAFETY: deliberate overflow probe to exercise checked arithmetic.
    unsafe {
        try {
            Duration wrapped = big * 2;
            if wrapped.is_zero() { return 24; }
        } catch (ArithmeticException e) {
            caught = true;
        }
    }
    if not caught { return 25; }

    caught = false;
    // SAFETY: deliberate overflow probe to exercise checked arithmetic.
    unsafe {
        try {
            Duration wrapped = Duration.from_seconds(9223372037);
            if wrapped.is_zero() { return 26; }
        } catch (ArithmeticException e) {
            caught = true;
        }
    }
    if not caught { return 27; }

    caught = false;
    // SAFETY: deliberate overflow probe to exercise checked arithmetic.
    unsafe {
        try {
            Duration wrapped = Duration.from_microseconds(-9223372036854776);
            if wrapped.is_zero() { return 28; }
        } catch (ArithmeticException e) {
            caught = true;
        }
    }
    if not caught { return 29; }

    // Boundary values that must not overflow.
    Duration min_d = Duration.from_nanoseconds(-9223372036854775807 - 1);
    if min_d.as_nanoseconds() != -9223372036854775807 - 1 { return 30; }
    Duration max_sec = Duration.from_seconds(9223372036);
    if max_sec.as_seconds() != 9223372036 { return 31; }
    if (Duration.from_nanoseconds(0) - big).as_nanoseconds() != -9223372036854775807 { return 32; }
    if (min_d * 1).as_nanoseconds() != -9223372036854775807 - 1 { return 33; }
    caught = false;
    // SAFETY: deliberate overflow probe: -INT64_MIN does not fit i64.
    unsafe {
        try {
            Duration wrapped = min_d * -1;
            if wrapped.is_zero() { return 330; }
        } catch (ArithmeticException e) {
            caught = true;
        }
    }
    if not caught { return 331; }

    SteadyTime t0 = SteadyTime();
    if t0 != SteadyTime() { return 34; }
    SteadyTime t1 = SteadyTime.now();
    sleep(Duration.from_milliseconds(5));
    SteadyTime t2 = SteadyTime.now();
    if not (t2 > t1) { return 35; }
    Duration elapsed = t2.duration_since(t1);
    if elapsed.as_milliseconds() < 5 { return 36; }
    Duration since_zero = t1.duration_since(t0);
    if not (since_zero >= Duration()) { return 37; }
    SteadyTime moved = t1 + Duration.from_seconds(3);
    if moved - t1 != Duration.from_seconds(3) { return 38; }
    if t2 - t1 <= Duration() { return 39; }
    Duration e2 = t2.elapsed();
    if e2 < Duration() { return 40; }

    // Non-positive sleeps return immediately.
    sleep(Duration());
    sleep(Duration.from_nanoseconds(-5));

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"std time ok"); }
    return 0;
}
