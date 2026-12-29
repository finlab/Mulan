// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.comptime;

// std.time — physical duration, monotonic clock point, and thread sleep.
// See spec/lib_spec/datetime-api.md §2.

// Task-runtime sleep hook (wait-primitive v2): parks a carrier task until its deadline;
// non-task contexts fall back to an OS sleep inside the runtime. Only declared on targets
// that have the task runtime backend (x86_64 Windows/Linux); elsewhere `sleep` calls
// `platform_sleep` and the declaration must not pull the task runtime into the link.
#if not is_single_threaded and ((target_arch == TargetArch.X86_64 and target_os != TargetOS.MacOS) or (target_arch == TargetArch.AArch64 and target_os != TargetOS.Windows)) {
extern void muc_task_sleep_ns(long nanoseconds);
}

private const long INT64_MAX = 9223372036854775807;
private const long INT64_MIN = -9223372036854775807 - 1;

private long checked_add(long a, long b) {
    if b > 0 and a > INT64_MAX - b { throw ArithmeticException(); }
    if b < 0 and a < INT64_MIN - b { throw ArithmeticException(); }
    return a + b;
}

private long checked_sub(long a, long b) {
    if b > 0 and a < INT64_MIN + b { throw ArithmeticException(); }
    if b < 0 and a > INT64_MAX + b { throw ArithmeticException(); }
    return a - b;
}

private long checked_mul(long a, long b) {
    if a == 0 or b == 0 { return 0; }
    ulong mag_a = 0;
    if a >= 0 { mag_a = a as ulong; } else { mag_a = (0 as ulong) - (a as ulong); }
    ulong mag_b = 0;
    if b >= 0 { mag_b = b as ulong; } else { mag_b = (0 as ulong) - (b as ulong); }
    const bool negative = (a < 0) != (b < 0);
    ulong limit = (INT64_MAX as ulong);
    if negative { limit = limit + 1; }
    if mag_a > limit / mag_b { throw ArithmeticException(); }
    const ulong result_mag = mag_a * mag_b;
    if negative { return ((0 as ulong) - result_mag) as long; }
    return result_mag as long;
}

#if target_os == TargetOS.Windows {
    private extern int QueryPerformanceCounter(long* counter);
    private extern int QueryPerformanceFrequency(long* frequency);
    private extern void Sleep(uint milliseconds);

    long steady_now_ns() {
        long ticks = 0;
        long frequency = 0;
        // SAFETY: QueryPerformanceCounter writes one 64-bit tick count through the pointer.
        unsafe { QueryPerformanceCounter(&ticks); }
        // SAFETY: QueryPerformanceFrequency writes one 64-bit ticks-per-second value through the pointer.
        unsafe { QueryPerformanceFrequency(&frequency); }
        if frequency <= 0 { throw ArithmeticException(); }
        // Split into whole seconds and remainder before scaling so the multiply cannot overflow for
        // plausible frequencies; the fractional term is evaluated in unsigned 64-bit.
        long seconds = ticks / frequency;
        long remainder = ticks % frequency;
        if remainder < 0 {
            seconds -= 1;
            remainder += frequency;
        }
        const long whole = checked_mul(seconds, 1000000000);
        const ulong fractional_ticks = (remainder as ulong) * (1000000000 as ulong);
        const long fractional = (fractional_ticks / (frequency as ulong)) as long;
        return checked_add(whole, fractional);
    }

    void platform_sleep(long nanoseconds) {
        long remaining = nanoseconds;
        while remaining > 0 {
            long millis = remaining / 1000000;
            if remaining % 1000000 != 0 { millis += 1; }
            // Wake at most once per second to keep the Sleep argument in DWORD range and to
            // re-measure elapsed time against the monotonic clock.
            if millis > 1000 { millis = 1000; }
            const long before = steady_now_ns();
            // SAFETY: Sleep blocks only the calling OS thread for the requested milliseconds.
            unsafe { Sleep(millis as uint); }
            const long after = steady_now_ns();
            long elapsed = checked_sub(after, before);
            if elapsed <= 0 { elapsed = millis * 1000000; }
            remaining -= elapsed;
        }
    }
}
#elif target_os == TargetOS.Linux {
    private struct Timespec {
        long tv_sec;
        long tv_nsec;
    }

    private const int CLOCK_MONOTONIC = 1;
    private extern int clock_gettime(int clock_id, Timespec* ts);
    private extern int nanosleep(const Timespec* req, Timespec* rem);

    long steady_now_ns() {
        Timespec ts = Timespec();
        // SAFETY: clock_gettime writes one Timespec value through the pointer for a valid clock id.
        unsafe { clock_gettime(CLOCK_MONOTONIC, &ts); }
        return checked_add(checked_mul(ts.tv_sec, 1000000000), ts.tv_nsec);
    }

    void platform_sleep(long nanoseconds) {
        Timespec req = Timespec();
        req.tv_sec = nanoseconds / 1000000000;
        req.tv_nsec = nanoseconds % 1000000000;
        while true {
            Timespec rem = Timespec();
            int rc = 0;
            // SAFETY: nanosleep reads req and writes the remaining interval to rem; both point to valid Timespec values.
            unsafe { rc = nanosleep(&req, &rem); }
            if rc == 0 { return; }
            if rem.tv_sec < 0 or (rem.tv_sec == 0 and rem.tv_nsec <= 0) { return; }
            req.tv_sec = rem.tv_sec;
            req.tv_nsec = rem.tv_nsec;
        }
    }
}
#elif target_os == TargetOS.MacOS {
    private struct Timespec {
        long tv_sec;
        long tv_nsec;
    }

    private const int CLOCK_MONOTONIC = 6;
    private extern int clock_gettime(int clock_id, Timespec* ts);
    private extern int nanosleep(const Timespec* req, Timespec* rem);

    long steady_now_ns() {
        Timespec ts = Timespec();
        // SAFETY: clock_gettime writes one Timespec value through the pointer for a valid clock id.
        unsafe { clock_gettime(CLOCK_MONOTONIC, &ts); }
        return checked_add(checked_mul(ts.tv_sec, 1000000000), ts.tv_nsec);
    }

    void platform_sleep(long nanoseconds) {
        Timespec req = Timespec();
        req.tv_sec = nanoseconds / 1000000000;
        req.tv_nsec = nanoseconds % 1000000000;
        while true {
            Timespec rem = Timespec();
            int rc = 0;
            // SAFETY: nanosleep reads req and writes the remaining interval to rem; both point to valid Timespec values.
            unsafe { rc = nanosleep(&req, &rem); }
            if rc == 0 { return; }
            if rem.tv_sec < 0 or (rem.tv_sec == 0 and rem.tv_nsec <= 0) { return; }
            req.tv_sec = rem.tv_sec;
            req.tv_nsec = rem.tv_nsec;
        }
    }
}
#else {
    #error "std.time: no monotonic clock backend for this target"
}

public const struct Duration {
private:
    long ns;

    private Duration(long raw_ns) {
        ns = raw_ns;
    }

public:
    public Duration() {
        ns = 0;
    }

    public static Duration from_nanoseconds(long nanoseconds) {
        return Duration(nanoseconds);
    }

    public static Duration from_microseconds(long microseconds) {
        return Duration(checked_mul(microseconds, 1000));
    }

    public static Duration from_milliseconds(long milliseconds) {
        return Duration(checked_mul(milliseconds, 1000000));
    }

    public static Duration from_seconds(long seconds) {
        return Duration(checked_mul(seconds, 1000000000));
    }

    public long as_nanoseconds() const {
        return ns;
    }

    public long as_microseconds() const {
        return ns / 1000;
    }

    public long as_milliseconds() const {
        return ns / 1000000;
    }

    public long as_seconds() const {
        return ns / 1000000000;
    }

    public bool is_zero() const {
        return ns == 0;
    }

    public bool is_negative() const {
        return ns < 0;
    }

    public static Duration operator+(Duration a, Duration b) {
        return Duration(checked_add(a.ns, b.ns));
    }

    public static Duration operator-(Duration a, Duration b) {
        return Duration(checked_sub(a.ns, b.ns));
    }

    public static Duration operator*(Duration a, long factor) {
        return Duration(checked_mul(a.ns, factor));
    }

    public static Duration operator*(long factor, Duration a) {
        return Duration(checked_mul(factor, a.ns));
    }

    public static bool operator==(const ref Duration a, const ref Duration b) {
        return a.ns == b.ns;
    }

    public static bool operator!=(const ref Duration a, const ref Duration b) {
        return a.ns != b.ns;
    }

    public static bool operator<(const ref Duration a, const ref Duration b) {
        return a.ns < b.ns;
    }

    public static bool operator<=(const ref Duration a, const ref Duration b) {
        return a.ns <= b.ns;
    }

    public static bool operator>(const ref Duration a, const ref Duration b) {
        return a.ns > b.ns;
    }

    public static bool operator>=(const ref Duration a, const ref Duration b) {
        return a.ns >= b.ns;
    }
}

public const struct SteadyTime {
private:
    long ns;

    private SteadyTime(long raw_ns) {
        ns = raw_ns;
    }

public:
    public SteadyTime() {
        ns = 0;
    }

    public static SteadyTime now() {
        return SteadyTime(steady_now_ns());
    }

    public Duration elapsed() const {
        return Duration.from_nanoseconds(checked_sub(steady_now_ns(), ns));
    }

    public Duration duration_since(SteadyTime earlier) const {
        return Duration.from_nanoseconds(checked_sub(ns, earlier.ns));
    }

    public static SteadyTime operator+(SteadyTime t, Duration d) {
        return SteadyTime(checked_add(t.ns, d.as_nanoseconds()));
    }

    public static SteadyTime operator-(SteadyTime t, Duration d) {
        return SteadyTime(checked_sub(t.ns, d.as_nanoseconds()));
    }

    public static Duration operator-(SteadyTime a, SteadyTime b) {
        return Duration.from_nanoseconds(checked_sub(a.ns, b.ns));
    }

    public static bool operator==(const ref SteadyTime a, const ref SteadyTime b) {
        return a.ns == b.ns;
    }

    public static bool operator!=(const ref SteadyTime a, const ref SteadyTime b) {
        return a.ns != b.ns;
    }

    public static bool operator<(const ref SteadyTime a, const ref SteadyTime b) {
        return a.ns < b.ns;
    }

    public static bool operator<=(const ref SteadyTime a, const ref SteadyTime b) {
        return a.ns <= b.ns;
    }

    public static bool operator>(const ref SteadyTime a, const ref SteadyTime b) {
        return a.ns > b.ns;
    }

    public static bool operator>=(const ref SteadyTime a, const ref SteadyTime b) {
        return a.ns >= b.ns;
    }
}

public void sleep(Duration duration) {
    const long nanoseconds = duration.as_nanoseconds();
    if nanoseconds <= 0 { return; }
#if is_single_threaded or ((target_arch == TargetArch.X86_64 and target_os == TargetOS.MacOS) or (target_arch == TargetArch.AArch64 and target_os == TargetOS.Windows)) {
    // No task runtime on this build/target (single-threaded, non-x86_64, or macOS):
    // block the OS thread.
    platform_sleep(nanoseconds);
}
#else {
    // Task-aware: a carrier task (including the main root task) parks until the runtime
    // timer fires; std.thread root tasks and plain OS threads sleep the OS thread.
    // SAFETY: runtime sleep hook parks a carrier task or sleeps a plain OS thread.
    unsafe { muc_task_sleep_ns(nanoseconds); }
}
}
