// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.comptime;
use std.time;
use std.string;

// std.datetime — absolute instants, civil calendar types, UTC offsets, the
// ISO 8601 text subset, and pattern text. See spec/lib_spec/datetime-api.md §3.

private const long INT64_MAX = 9223372036854775807;
private const long INT64_MIN = -9223372036854775807 - 1;
private const long INT32_MIN = -2147483648;
private const long INT32_MAX = 2147483647;
private const long MICROS_PER_SECOND = 1000000;
private const long NANOS_PER_SECOND = 1000000000;
private const long MICROS_PER_DAY = 86400000000;
private const long NANOS_PER_DAY = 86400000000000;
private const long MAX_MICRO_DAYS = 106751991;
private const long MIN_MICRO_DAYS = -106751992;
private const long MIN_MICRO_DAY_OFFSET = 71945224192; // micros from that day's 00:00 to INT64_MIN
private const long MAX_NANO_DAYS = 106751;
private const long MIN_NANO_DAYS = -106752;
private const long MIN_NANO_DAY_OFFSET = 763145224192; // nanos from that day's 00:00 to INT64_MIN
private const long MAX_DURATION_MICROS = 9223372036854775;

public const class DateTimeException : Exception {
public:
    public DateTimeException() {
    }
}

public enum Weekday {
    Monday = 1,
    Tuesday = 2,
    Wednesday = 3,
    Thursday = 4,
    Friday = 5,
    Saturday = 6,
    Sunday = 7,
}

public variant DateTimeParseError {
    Syntax isize;
    Range isize;
}

public extend DateTimeParseError {
    String to_string() const {
        return this.describe();
    }

    String describe() const {
        return match this {
            DateTimeParseError.Syntax(offset):
                f"date-time syntax error at byte offset {offset}";
            DateTimeParseError.Range(offset):
                f"date-time range error at byte offset {offset}";
        };
    }
}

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
    ulong limit = INT64_MAX as ulong;
    if negative { limit = limit + 1; }
    if mag_a > limit / mag_b { throw ArithmeticException(); }
    const ulong result_mag = mag_a * mag_b;
    if negative { return ((0 as ulong) - result_mag) as long; }
    return result_mag as long;
}

private long floor_div(long a, long b) {
    long q = a / b;
    if a % b < 0 { q -= 1; }
    return q;
}

private long floor_mod(long a, long b) {
    long r = a % b;
    if r < 0 { r += b; }
    return r;
}

private Duration duration_from_nanos_diff(long a, long b) {
    ulong mag = 0;
    bool negative = false;
    if a >= b {
        mag = (a as ulong) - (b as ulong);
    } else {
        negative = true;
        mag = (b as ulong) - (a as ulong);
    }
    if negative {
        const ulong limit = (INT64_MAX as ulong) + 1;
        if mag > limit { throw ArithmeticException(); }
        return Duration.from_nanoseconds(((0 as ulong) - mag) as long);
    }
    if mag > (INT64_MAX as ulong) { throw ArithmeticException(); }
    return Duration.from_nanoseconds(mag as long);
}

private Duration duration_from_micros_diff(long a, long b) {
    ulong mag = 0;
    bool negative = false;
    if a >= b {
        mag = (a as ulong) - (b as ulong);
    } else {
        negative = true;
        mag = (b as ulong) - (a as ulong);
    }
    if mag > (MAX_DURATION_MICROS as ulong) { throw ArithmeticException(); }
    const ulong nanos_mag = mag * (1000 as ulong);
    if negative {
        return Duration.from_nanoseconds(((0 as ulong) - nanos_mag) as long);
    }
    return Duration.from_nanoseconds(nanos_mag as long);
}

// Rounds a Duration's nanoseconds to microseconds, ties away from zero.
private long duration_micros_rounded(Duration d) {
    const long ns = d.as_nanoseconds();
    ulong mag = 0;
    if ns >= 0 { mag = ns as ulong; } else { mag = (0 as ulong) - (ns as ulong); }
    const ulong rounded = (mag + (500 as ulong)) / (1000 as ulong);
    if ns >= 0 { return rounded as long; }
    return ((0 as ulong) - rounded) as long;
}

private bool is_leap_year_long(long year) {
    if year % 4 != 0 { return false; }
    if year % 100 != 0 { return true; }
    return year % 400 == 0;
}

private int month_length(long year, int month) {
    if month == 2 {
        if is_leap_year_long(year) { return 29; }
        return 28;
    }
    if month == 4 or month == 6 or month == 9 or month == 11 { return 30; }
    return 31;
}

// Proleptic Gregorian days since 1970-01-01 (Howard Hinnant's algorithm, integer only).
private long days_from_civil(long year, int month, int day) {
    long yy = year;
    if month <= 2 { yy -= 1; }
    const long era = floor_div(yy, 400);
    const long yoe = yy - era * 400;
    long mp = (month as long) + 9;
    if month > 2 { mp = (month as long) - 3; }
    const long doy = (153 * mp + 2) / 5 + (day as long) - 1;
    const long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

private struct DayParts {
    long year;
    int month;
    int day;
}

private DayParts civil_from_days(long epoch_days) {
    const long z = epoch_days + 719468;
    const long era = floor_div(z, 146097);
    const long doe = z - era * 146097;
    const long yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    long year = yoe + era * 400;
    const long doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const long mp = (5 * doy + 2) / 153;
    const int day = ((doy - (153 * mp + 2) / 5 + 1) as int);
    long month = mp + 3;
    if mp >= 10 { month = mp - 9; }
    if month <= 2 { year += 1; }
    DayParts parts = DayParts();
    parts.year = year;
    parts.month = month as int;
    parts.day = day;
    return parts;
}

private String pad_unsigned(long value, int width) {
    String digits = f"{value}";
    const int have = digits.length() as int;
    if have >= width { return digits; }
    StringBuilder sb = StringBuilder();
    int zeros = width - have;
    int i = 0;
    while i < zeros {
        sb.append_char('0');
        i += 1;
    }
    sb.append(digits);
    return sb.to_string();
}

private String format_year(long year) {
    StringBuilder sb = StringBuilder();
    if year >= 0 and year <= 9999 {
        sb.append(pad_unsigned(year, 4));
        return sb.to_string();
    }
    if year < 0 {
        sb.append_char('-');
        sb.append(pad_unsigned(0 - year, 4));
    } else {
        sb.append_char('+');
        sb.append(pad_unsigned(year, 4));
    }
    return sb.to_string();
}

// Canonical fractional-second text: '.' plus digits with trailing zeros trimmed, empty when zero.
private String fraction_suffix(long value, int width) {
    if value == 0 { return ""; }
    long trimmed = value;
    int removed = 0;
    while trimmed % 10 == 0 {
        trimmed /= 10;
        removed += 1;
    }
    StringBuilder sb = StringBuilder();
    sb.append_char('.');
    sb.append(pad_unsigned(trimmed, width - removed));
    return sb.to_string();
}

private void append_date_fields(ref StringBuilder sb, DayParts parts) {
    sb.append(format_year(parts.year));
    sb.append_char('-');
    sb.append(pad_unsigned(parts.month as long, 2));
    sb.append_char('-');
    sb.append(pad_unsigned(parts.day as long, 2));
}

private void append_time_fields(ref StringBuilder sb, long time_micros, int frac_width) {
    const long total_seconds = time_micros / MICROS_PER_SECOND;
    const long subsec = time_micros % MICROS_PER_SECOND;
    sb.append(pad_unsigned(total_seconds / 3600, 2));
    sb.append_char(':');
    sb.append(pad_unsigned((total_seconds / 60) % 60, 2));
    sb.append_char(':');
    sb.append(pad_unsigned(total_seconds % 60, 2));
    sb.append(fraction_suffix(subsec, frac_width));
}

private void append_time_nanos(ref StringBuilder sb, long time_nanos) {
    const long total_seconds = time_nanos / NANOS_PER_SECOND;
    const long subsec = time_nanos % NANOS_PER_SECOND;
    sb.append(pad_unsigned(total_seconds / 3600, 2));
    sb.append_char(':');
    sb.append(pad_unsigned((total_seconds / 60) % 60, 2));
    sb.append_char(':');
    sb.append(pad_unsigned(total_seconds % 60, 2));
    sb.append(fraction_suffix(subsec, 9));
}

private String format_offset_suffix(int seconds) {
    if seconds == 0 { return "Z"; }
    // RFC 3339 / this ISO subset renders offsets to minute precision; an offset
    // with non-zero seconds (for example historical LMT offsets exposed by a
    // TimeZone) has no faithful text form here, so reject instead of truncating.
    if seconds % 60 != 0 { throw new DateTimeException(); }
    StringBuilder sb = StringBuilder();
    long mag = 0;
    if seconds < 0 {
        sb.append_char('-');
        mag = -(seconds as long);
    } else {
        sb.append_char('+');
        mag = seconds as long;
    }
    sb.append(pad_unsigned(mag / 3600, 2));
    sb.append_char(':');
    sb.append(pad_unsigned((mag % 3600) / 60, 2));
    return sb.to_string();
}

// Truncated-toward-zero whole seconds between two (floor seconds, positive subsecond) pairs.
private long trunc_seconds_between(long sec_a, long sub_a, long sec_b, long sub_b) {
    const long d_sec = sec_b - sec_a;
    const long d_rem = sub_b - sub_a;
    if d_sec > 0 {
        if d_rem < 0 { return d_sec - 1; }
        return d_sec;
    }
    if d_sec < 0 {
        if d_rem > 0 { return d_sec + 1; }
        return d_sec;
    }
    return 0;
}

private double span_days(long a, long b, long scale) {
    const long days_a = floor_div(a, scale);
    const long rem_a = floor_mod(a, scale);
    const long days_b = floor_div(b, scale);
    const long rem_b = floor_mod(b, scale);
    const long day_diff = days_b - days_a;
    const long rem_diff = rem_b - rem_a;
    return (day_diff as double) + ((rem_diff as double) / (scale as double));
}

private void validate_civil_fields(long year, int month, int day, int hour, int minute, int second, int microsecond) {
    if month < 1 or month > 12 { throw new DateTimeException(); }
    if day < 1 or day > month_length(year, month) { throw new DateTimeException(); }
    if hour < 0 or hour > 23 { throw new DateTimeException(); }
    if minute < 0 or minute > 59 { throw new DateTimeException(); }
    if second < 0 or second > 59 { throw new DateTimeException(); }
    if microsecond < 0 or microsecond > 999999 { throw new DateTimeException(); }
}

private struct MicrosOut {
    long micros;
    bool ok;
}

private MicrosOut civil_to_micros(long year, int month, int day, int hour, int minute, int second, long micros_of_second) {
    MicrosOut out = MicrosOut();
    out.micros = 0;
    out.ok = false;
    const long days = days_from_civil(year, month, day);
    if days < MIN_MICRO_DAYS or days > MAX_MICRO_DAYS { return out; }
    const long time_seconds = ((hour as long) * 60 + (minute as long)) * 60 + (second as long);
    const long time_micros = time_seconds * MICROS_PER_SECOND + micros_of_second;
    if days == MIN_MICRO_DAYS {
        // The first instant of this day is below INT64_MIN, so the day start is not
        // representable; instants from INT64_MIN onward are.
        if time_micros < MIN_MICRO_DAY_OFFSET { return out; }
        out.micros = INT64_MIN + (time_micros - MIN_MICRO_DAY_OFFSET);
        out.ok = true;
        return out;
    }
    const long day_micros = days * MICROS_PER_DAY;
    if day_micros > INT64_MAX - time_micros { return out; }
    if day_micros < INT64_MIN + time_micros { return out; }
    out.micros = day_micros + time_micros;
    out.ok = true;
    return out;
}

private struct NanosOut {
    long nanos;
    bool ok;
}

private NanosOut civil_to_nanos(long year, int month, int day, int hour, int minute, int second, long nanos_of_second) {
    NanosOut out = NanosOut();
    out.nanos = 0;
    out.ok = false;
    const long days = days_from_civil(year, month, day);
    if days < MIN_NANO_DAYS or days > MAX_NANO_DAYS { return out; }
    const long time_seconds = ((hour as long) * 60 + (minute as long)) * 60 + (second as long);
    const long time_nanos = time_seconds * NANOS_PER_SECOND + nanos_of_second;
    if days == MIN_NANO_DAYS {
        // The day start overflows i64; only instants from INT64_MIN onward fit.
        if time_nanos < MIN_NANO_DAY_OFFSET { return out; }
        out.nanos = INT64_MIN + (time_nanos - MIN_NANO_DAY_OFFSET);
        out.ok = true;
        return out;
    }
    const long day_nanos = days * NANOS_PER_DAY;
    if day_nanos > INT64_MAX - time_nanos { return out; }
    if day_nanos < INT64_MIN + time_nanos { return out; }
    out.nanos = day_nanos + time_nanos;
    out.ok = true;
    return out;
}

// Combine a civil day number with a non-negative microseconds-of-day, handling the
// partial day at the negative i64 edge whose 00:00 lies below INT64_MIN.
private long micros_from_day_and_time(long days, long time_micros) {
    if days < MIN_MICRO_DAYS or days > MAX_MICRO_DAYS { throw new DateTimeException(); }
    if days == MIN_MICRO_DAYS {
        if time_micros < MIN_MICRO_DAY_OFFSET { throw new DateTimeException(); }
        return INT64_MIN + (time_micros - MIN_MICRO_DAY_OFFSET);
    }
    const long day_micros = days * MICROS_PER_DAY;
    if day_micros > INT64_MAX - time_micros { throw new DateTimeException(); }
    if day_micros < INT64_MIN + time_micros { throw new DateTimeException(); }
    return day_micros + time_micros;
}

private long scale_fraction(long frac, int digits, int target_digits) {
    long value = frac;
    int count = digits;
    while count < target_digits {
        value = value * 10;
        count += 1;
    }
    return value;
}

private struct Scan {
    String text;
    isize pos;
    bool failed;
    bool range_error;
    isize error_offset;
    isize date_year_start;
    long year;
    long month;
    long day;
    long hour;
    long minute;
    long second;
    long fraction;
    int fraction_digits;
    long offset_seconds;

    public Scan(String source) {
        text = source;
        pos = 0;
        failed = false;
        range_error = false;
        error_offset = 0;
        date_year_start = 0;
        year = 0;
        month = 0;
        day = 0;
        hour = 0;
        minute = 0;
        second = 0;
        fraction = 0;
        fraction_digits = 0;
        offset_seconds = 0;
    }

    public void fail_syntax(isize at) {
        if not failed {
            failed = true;
            range_error = false;
            error_offset = at;
        }
    }

    public void fail_range(isize at) {
        if not failed {
            failed = true;
            range_error = true;
            error_offset = at;
        }
    }

    public int peek() const {
        if pos >= text.length() { return -1; }
        return text[pos] as int;
    }

    public int consume_digit() {
        if pos >= text.length() { return -1; }
        const int c = text[pos] as int;
        if c < 48 or c > 57 { return -1; }
        pos += 1;
        return c - 48;
    }

    public bool expect(int ch) {
        if pos >= text.length() {
            fail_syntax(pos);
            return false;
        }
        if (text[pos] as int) != ch {
            fail_syntax(pos);
            return false;
        }
        pos += 1;
        return true;
    }

    // Match one complete UTF-8 character from `pattern` at `start`, reporting the
    // character's starting byte offset on mismatch (never a continuation byte position).
    public bool expect_utf8(String pattern, isize start) {
        isize end = start + 1;
        const isize n = pattern.length();
        while end < n and (((pattern[end] as int) & 0xC0) == 0x80) { end += 1; }
        const isize length = end - start;
        if pos + length > text.length() {
            fail_syntax(pos);
            return false;
        }
        isize k = 0;
        while k < length {
            if (text[pos + k] != pattern[start + k]) {
                fail_syntax(pos);
                return false;
            }
            k += 1;
        }
        pos += length;
        return true;
    }

    public long read_fixed(int count) {
        long value = 0;
        int i = 0;
        while i < count {
            const int d = consume_digit();
            if d < 0 {
                fail_syntax(pos);
                return 0;
            }
            value = value * 10 + (d as long);
            i += 1;
        }
        return value;
    }

    public bool expect_end() {
        if pos != text.length() {
            fail_syntax(pos);
            return false;
        }
        return true;
    }

    public bool read_date() {
        const isize year_start = pos;
        date_year_start = year_start;
        long digits = 0;
        int sign = 1;
        bool expanded = false;
        const int first = peek();
        if first == 43 or first == 45 {
            expanded = true;
            if first == 45 { sign = -1; }
            pos += 1;
        }
        if expanded {
            int count = 0;
            while true {
                const int d = consume_digit();
                if d < 0 { break; }
                if digits > 100000000 {
                    fail_range(year_start);
                    return false;
                }
                digits = digits * 10 + (d as long);
                count += 1;
            }
            if count < 4 {
                fail_syntax(pos);
                return false;
            }
        } else {
            int i = 0;
            while i < 4 {
                const int d = consume_digit();
                if d < 0 {
                    fail_syntax(pos);
                    return false;
                }
                digits = digits * 10 + (d as long);
                i += 1;
            }
            const int extra = peek();
            if extra >= 48 and extra <= 57 {
                fail_syntax(pos);
                return false;
            }
        }
        const long y = digits * (sign as long);
        if not expect(45) { return false; }
        const isize month_start = pos;
        const long m = read_fixed(2);
        if failed { return false; }
        if not expect(45) { return false; }
        const isize day_start = pos;
        const long d = read_fixed(2);
        if failed { return false; }
        if m < 1 or m > 12 {
            fail_range(month_start);
            return false;
        }
        const long max_day = month_length(y, m as int) as long;
        if d < 1 or d > max_day {
            fail_range(day_start);
            return false;
        }
        year = y;
        month = m;
        day = d;
        return true;
    }

    public bool read_time(int max_fraction_digits) {
        const isize hour_start = pos;
        const long hh = read_fixed(2);
        if failed { return false; }
        if not expect(58) { return false; }
        const isize minute_start = pos;
        const long mm = read_fixed(2);
        if failed { return false; }
        if not expect(58) { return false; }
        const isize second_start = pos;
        const long ss = read_fixed(2);
        if failed { return false; }
        if hh > 23 {
            fail_range(hour_start);
            return false;
        }
        if mm > 59 {
            fail_range(minute_start);
            return false;
        }
        if ss > 59 {
            fail_range(second_start);
            return false;
        }
        long frac = 0;
        int frac_digits = 0;
        if peek() == 46 {
            pos += 1;
            while true {
                const int d = consume_digit();
                if d < 0 { break; }
                if frac_digits == max_fraction_digits {
                    fail_syntax(pos - 1);
                    return false;
                }
                frac = frac * 10 + (d as long);
                frac_digits += 1;
            }
            if frac_digits == 0 {
                fail_syntax(pos);
                return false;
            }
        }
        hour = hh;
        minute = mm;
        second = ss;
        fraction = frac;
        fraction_digits = frac_digits;
        return true;
    }

    public bool read_zone() {
        const int c = peek();
        if c < 0 {
            fail_syntax(pos);
            return false;
        }
        if c == 90 {
            pos += 1;
            offset_seconds = 0;
            return true;
        }
        if c != 43 and c != 45 {
            fail_syntax(pos);
            return false;
        }
        const isize zone_start = pos;
        int sign = 1;
        if c == 45 { sign = -1; }
        pos += 1;
        const long oh = read_fixed(2);
        if failed { return false; }
        if not expect(58) { return false; }
        const long om = read_fixed(2);
        if failed { return false; }
        if oh > 18 {
            fail_range(zone_start);
            return false;
        }
        if om > 59 {
            fail_range(zone_start);
            return false;
        }
        const long total = oh * 3600 + om * 60;
        if total > 64800 {
            fail_range(zone_start);
            return false;
        }
        offset_seconds = total * (sign as long);
        return true;
    }
}

private DateTimeParseError parse_error_from(Scan s) {
    if s.range_error {
        return DateTimeParseError.Range(s.error_offset);
    }
    return DateTimeParseError.Syntax(s.error_offset);
}

// --- Pattern text (spec/lib_spec/datetime-api.md, "Pattern text") ---

private const int PATTERN_DATE = 0;
private const int PATTERN_TIME = 1;
private const int PATTERN_DATETIME = 2;
private const int PATTERN_TIMESTAMP = 3;
private const int PATTERN_NANO = 4;

private const int FIELD_YEAR = 1;
private const int FIELD_MONTH = 2;
private const int FIELD_DAY = 4;
private const int FIELD_DOY = 8;
private const int FIELD_HOUR = 16;
private const int FIELD_MINUTE = 32;
private const int FIELD_SECOND = 64;
private const int FIELD_FRACTION = 128;
private const int FIELD_OFFSET = 256;
private const int FIELD_DATE = 15;
private const int FIELD_TIME = 240;
private const int FIELD_ALL = 511;

private struct PatternFields {
    long year;
    int month;
    int day;
    int day_of_year;
    int hour;
    int minute;
    int second;
    long fraction;        // subsecond in units of 10^-frac_unit_digits
    int frac_unit_digits; // 6 for microsecond types, 9 for NanoTimestamp
    long offset_seconds;

    public PatternFields() {
        year = 0;
        month = 0;
        day = 0;
        day_of_year = 0;
        hour = 0;
        minute = 0;
        second = 0;
        fraction = 0;
        frac_unit_digits = 6;
        offset_seconds = 0;
    }
}

private struct PatternParseOut {
    bool ok;
    DateTimeParseError error;
    PatternFields fields;
    isize year_start;
}

private int pattern_target_allowed(int target) {
    if target == PATTERN_DATE { return FIELD_DATE; }
    if target == PATTERN_TIME { return FIELD_TIME; }
    if target == PATTERN_DATETIME { return FIELD_DATE | FIELD_TIME; }
    return FIELD_ALL;
}

private int pattern_target_max_frac(int target) {
    if target == PATTERN_NANO { return 9; }
    return 6;
}

private bool pattern_is_ascii_letter(int c) {
    return (c >= 65 and c <= 90) or (c >= 97 and c <= 122);
}

private bool pattern_is_digit(int c) {
    return c >= 48 and c <= 57;
}

private int pattern_field_bit(int c) {
    if c == 121 { return FIELD_YEAR; }    // y
    if c == 77 { return FIELD_MONTH; }    // M
    if c == 100 { return FIELD_DAY; }     // d
    if c == 68 { return FIELD_DOY; }      // D
    if c == 72 { return FIELD_HOUR; }     // H
    if c == 109 { return FIELD_MINUTE; }  // m
    if c == 115 { return FIELD_SECOND; }  // s
    if c == 83 { return FIELD_FRACTION; } // S
    if c == 88 { return FIELD_OFFSET; }   // X
    return 0;
}

private bool pattern_count_valid(int c, int count, int max_frac) {
    if c == 121 { return count == 4; }
    if c == 77 or c == 100 or c == 72 or c == 109 or c == 115 {
        return count == 1 or count == 2;
    }
    if c == 68 { return count >= 1 and count <= 3; }
    if c == 83 { return count >= 1 and count <= max_frac; }
    if c == 88 { return count == 3; }
    return false;
}

private bool pattern_var_single(int c, int count) {
    if count != 1 { return false; }
    return c == 77 or c == 100 or c == 68 or c == 72 or c == 109 or c == 115;
}

private bool pattern_next_is_numeric_field(String pattern, isize i) {
    const isize n = pattern.length();
    if i >= n { return false; }
    const int c = pattern[i] as int;
    if not pattern_is_ascii_letter(c) { return false; }
    const int bit = pattern_field_bit(c);
    return bit != 0 and bit != FIELD_OFFSET;
}

// True when the literal at pattern[i] starts with an ASCII digit, including a
// quoted literal whose first content character is a digit.
private bool pattern_literal_starts_digit(String pattern, isize i) {
    const isize n = pattern.length();
    if i >= n { return false; }
    const int c = pattern[i] as int;
    if pattern_is_digit(c) { return true; }
    if c == 39 {
        if i + 1 < n and (pattern[i + 1] as int) == 39 { return false; }
        if i + 1 < n and pattern_is_digit(pattern[i + 1] as int) { return true; }
    }
    return false;
}

// Index just past the literal at pattern[i]. A quoted literal ends at its closing
// quote ('' is an escaped quote); the two-byte form '' at top level is one quote.
private isize pattern_quoted_end(String pattern, isize i) {
    const isize n = pattern.length();
    if i + 1 < n and (pattern[i + 1] as int) == 39 {
        return i + 2;
    }
    isize j = i + 1;
    while j < n {
        const int c = pattern[j] as int;
        if c == 39 {
            if j + 1 < n and (pattern[j + 1] as int) == 39 {
                j += 2;
                continue;
            }
            return j + 1;
        }
        j += 1;
    }
    throw new DateTimeException();
}

// Parsing rejects incomplete or ambiguous patterns; formatting accepts every
// legal token subset (check_formatting rules are applied by pattern_format).
private void pattern_validate_parse(String pattern, int target) {
    const int allowed = pattern_target_allowed(target);
    const int max_frac = pattern_target_max_frac(target);
    int seen = 0;
    bool prev_numeric = false;
    bool prev_var = false;
    const isize n = pattern.length();
    isize i = 0;
    while i < n {
        const int c = pattern[i] as int;
        if c == 39 {
            if prev_var and pattern_literal_starts_digit(pattern, i) {
                throw new DateTimeException();
            }
            i = pattern_quoted_end(pattern, i);
            prev_numeric = false;
            prev_var = false;
            continue;
        }
        if pattern_is_ascii_letter(c) {
            isize j = i + 1;
            while j < n and (pattern[j] as int) == c { j += 1; }
            const int count = (j - i) as int;
            const int bit = pattern_field_bit(c);
            if bit == 0 or ((bit & allowed) == 0) { throw new DateTimeException(); }
            if not pattern_count_valid(c, count, max_frac) { throw new DateTimeException(); }
            if (seen & bit) != 0 { throw new DateTimeException(); }
            const bool cur_numeric = bit != FIELD_OFFSET;
            const bool cur_var = pattern_var_single(c, count);
            if cur_numeric and prev_numeric and (cur_var or prev_var) {
                throw new DateTimeException();
            }
            seen = seen | bit;
            prev_numeric = cur_numeric;
            prev_var = cur_var;
            i = j;
            continue;
        }
        if prev_var and pattern_is_digit(c) {
            throw new DateTimeException();
        }
        prev_numeric = false;
        prev_var = false;
        i += 1;
    }
    if (seen & FIELD_DOY) != 0 and (seen & (FIELD_MONTH | FIELD_DAY)) != 0 {
        throw new DateTimeException();
    }
    if not pattern_complete(seen, target) { throw new DateTimeException(); }
}

private bool pattern_complete(int seen, int target) {
    const bool has_date_md = (seen & FIELD_YEAR) != 0
        and (seen & FIELD_MONTH) != 0 and (seen & FIELD_DAY) != 0;
    const bool has_date_doy = (seen & FIELD_YEAR) != 0 and (seen & FIELD_DOY) != 0;
    const bool has_time = (seen & FIELD_HOUR) != 0
        and (seen & FIELD_MINUTE) != 0 and (seen & FIELD_SECOND) != 0;
    if target == PATTERN_DATE { return has_date_md or has_date_doy; }
    if target == PATTERN_TIME { return has_time; }
    return (has_date_md or has_date_doy) and has_time;
}

private void pattern_append_token(ref StringBuilder sb, int c, int count, PatternFields f) {
    if c == 121 {
        sb.append(format_year(f.year));
        return;
    }
    if c == 77 {
        if count == 1 { sb.append(pad_unsigned(f.month as long, 1)); }
        else { sb.append(pad_unsigned(f.month as long, 2)); }
        return;
    }
    if c == 100 {
        if count == 1 { sb.append(pad_unsigned(f.day as long, 1)); }
        else { sb.append(pad_unsigned(f.day as long, 2)); }
        return;
    }
    if c == 68 {
        if count == 1 { sb.append(pad_unsigned(f.day_of_year as long, 1)); }
        else if count == 2 {
            if f.day_of_year > 99 { throw new DateTimeException(); }
            sb.append(pad_unsigned(f.day_of_year as long, 2));
        } else { sb.append(pad_unsigned(f.day_of_year as long, 3)); }
        return;
    }
    if c == 72 {
        if count == 1 { sb.append(pad_unsigned(f.hour as long, 1)); }
        else { sb.append(pad_unsigned(f.hour as long, 2)); }
        return;
    }
    if c == 109 {
        if count == 1 { sb.append(pad_unsigned(f.minute as long, 1)); }
        else { sb.append(pad_unsigned(f.minute as long, 2)); }
        return;
    }
    if c == 115 {
        if count == 1 { sb.append(pad_unsigned(f.second as long, 1)); }
        else { sb.append(pad_unsigned(f.second as long, 2)); }
        return;
    }
    if c == 83 {
        long value = f.fraction;
        int drop = f.frac_unit_digits - count;
        while drop > 0 {
            value /= 10;
            drop -= 1;
        }
        sb.append(pad_unsigned(value, count));
        return;
    }
    sb.append(format_offset_suffix(f.offset_seconds as int));
}

private String pattern_format(String pattern, int allowed, PatternFields f) {
    StringBuilder sb = StringBuilder();
    const int max_frac = f.frac_unit_digits;
    const isize n = pattern.length();
    isize i = 0;
    while i < n {
        const int c = pattern[i] as int;
        if c == 39 {
            if i + 1 < n and (pattern[i + 1] as int) == 39 {
                sb.append("'");
                i += 2;
                continue;
            }
            i += 1;
            isize run_start = i;
            bool closed = false;
            while i < n {
                const int lc = pattern[i] as int;
                if lc == 39 {
                    if i + 1 < n and (pattern[i + 1] as int) == 39 {
                        if i > run_start { sb.append(pattern.substr(run_start, i - run_start)); }
                        sb.append("'");
                        i += 2;
                        run_start = i;
                        continue;
                    }
                    if i > run_start { sb.append(pattern.substr(run_start, i - run_start)); }
                    i += 1;
                    closed = true;
                    break;
                }
                i += 1;
            }
            if not closed { throw new DateTimeException(); }
            continue;
        }
        if pattern_is_ascii_letter(c) {
            isize j = i + 1;
            while j < n and (pattern[j] as int) == c { j += 1; }
            const int count = (j - i) as int;
            const int bit = pattern_field_bit(c);
            if bit == 0 or ((bit & allowed) == 0) { throw new DateTimeException(); }
            if not pattern_count_valid(c, count, max_frac) { throw new DateTimeException(); }
            if c == 121 {
                const bool fixed_width = pattern_next_is_numeric_field(pattern, j)
                    or pattern_literal_starts_digit(pattern, j);
                if fixed_width and (f.year < -9999 or f.year > 9999) {
                    throw new DateTimeException();
                }
            }
            pattern_append_token(sb, c, count, f);
            i = j;
            continue;
        }
        // Literal run: ASCII punctuation or UTF-8 text up to the next quote or letter.
        // Substrings are cut only at ASCII positions, which are UTF-8 boundaries.
        const isize run_start = i;
        i += 1;
        while i < n {
            const int lc = pattern[i] as int;
            if lc == 39 or pattern_is_ascii_letter(lc) { break; }
            i += 1;
        }
        sb.append(pattern.substr(run_start, i - run_start));
    }
    return sb.to_string();
}

private PatternParseOut pattern_parse_failed(Scan s) {
    PatternParseOut out = PatternParseOut();
    out.ok = false;
    out.error = parse_error_from(s);
    out.fields = PatternFields();
    out.year_start = 0;
    return out;
}

private PatternParseOut pattern_range_error(isize offset) {
    PatternParseOut out = PatternParseOut();
    out.ok = false;
    out.error = DateTimeParseError.Range(offset);
    out.fields = PatternFields();
    out.year_start = 0;
    return out;
}

private isize pattern_match_quoted(ref Scan s, String pattern, isize i) {
    const isize n = pattern.length();
    if i + 1 < n and (pattern[i + 1] as int) == 39 {
        s.expect(39);
        return i + 2;
    }
    isize j = i + 1;
    while j < n {
        const int c = pattern[j] as int;
        if c == 39 {
            if j + 1 < n and (pattern[j + 1] as int) == 39 {
                s.expect(39);
                j += 2;
                continue;
            }
            return j + 1;
        }
        if c >= 0x80 {
            if not s.expect_utf8(pattern, j) { return j; }
            const isize n2 = pattern.length();
            j += 1;
            while j < n2 and (((pattern[j] as int) & 0xC0) == 0x80) { j += 1; }
            continue;
        }
        s.expect(c);
        j += 1;
    }
    return j;
}

private long read_pattern_variable(ref Scan s, int max_digits) {
    const isize start = s.pos;
    long value = 0;
    int count = 0;
    while count < max_digits {
        const int d = s.consume_digit();
        if d < 0 { break; }
        value = value * 10 + (d as long);
        count += 1;
    }
    if count == 0 {
        s.fail_syntax(start);
        return 0;
    }
    return value;
}

private long read_pattern_year(ref Scan s, bool fixed_width) {
    const isize start = s.pos;
    int sign = 1;
    const int first = s.peek();
    const bool signed_flag = first == 43 or first == 45;
    if first == 43 or first == 45 {
        if first == 45 { sign = -1; }
        s.pos += 1;
    }
    long digits = 0;
    int count = 0;
    if fixed_width {
        while count < 4 {
            const int d = s.consume_digit();
            if d < 0 {
                s.fail_syntax(s.pos);
                return 0;
            }
            digits = digits * 10 + (d as long);
            count += 1;
        }
        return digits * (sign as long);
    }
    if not signed_flag {
        while count < 4 {
            const int d = s.consume_digit();
            if d < 0 {
                s.fail_syntax(s.pos);
                return 0;
            }
            digits = digits * 10 + (d as long);
            count += 1;
        }
        const int extra = s.peek();
        if extra >= 48 and extra <= 57 {
            s.fail_syntax(s.pos);
            return 0;
        }
        return digits;
    }
    while true {
        const int d = s.consume_digit();
        if d < 0 { break; }
        if digits > 100000000 {
            s.fail_range(start);
            return 0;
        }
        digits = digits * 10 + (d as long);
        count += 1;
    }
    if count < 4 {
        s.fail_syntax(s.pos);
        return 0;
    }
    return digits * (sign as long);
}

private long read_pattern_numeric(ref Scan s, int c, int count, bool year_fixed) {
    if c == 121 { return read_pattern_year(s, year_fixed); }
    if c == 83 { return s.read_fixed(count); }
    if count == 1 {
        if c == 68 { return read_pattern_variable(s, 3); }
        return read_pattern_variable(s, 2);
    }
    return s.read_fixed(count);
}

private PatternParseOut pattern_parse_fields(String text, String pattern, int target) {
    pattern_validate_parse(pattern, target);
    const int max_frac = pattern_target_max_frac(target);
    Scan s = Scan(text);
    long year = 0;
    int month = 0;
    int day = 0;
    int doy = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
    long fraction = 0;
    int fraction_count = 0;
    long offset_seconds = 0;
    bool has_doy = false;
    isize year_start = 0;
    isize month_start = 0;
    isize day_start = 0;
    isize doy_start = 0;
    isize hour_start = 0;
    isize minute_start = 0;
    isize second_start = 0;

    const isize n = pattern.length();
    isize pi = 0;
    while pi < n {
        const int pc = pattern[pi] as int;
        if pc == 39 {
            pi = pattern_match_quoted(s, pattern, pi);
            if s.failed { return pattern_parse_failed(s); }
            continue;
        }
        if pattern_is_ascii_letter(pc) {
            isize pj = pi + 1;
            while pj < n and (pattern[pj] as int) == pc { pj += 1; }
            const int count = (pj - pi) as int;
            const isize start = s.pos;
            if pc == 88 {
                if not s.read_zone() { return pattern_parse_failed(s); }
                offset_seconds = s.offset_seconds;
                pi = pj;
                continue;
            }
            bool year_fixed = false;
            if pc == 121 {
                year_fixed = pattern_next_is_numeric_field(pattern, pj)
                    or pattern_literal_starts_digit(pattern, pj);
            }
            const long v = read_pattern_numeric(s, pc, count, year_fixed);
            if s.failed { return pattern_parse_failed(s); }
            if pc == 121 {
                year = v;
                year_start = start;
            } else if pc == 77 {
                month = v as int;
                month_start = start;
            } else if pc == 100 {
                day = v as int;
                day_start = start;
            } else if pc == 68 {
                doy = v as int;
                doy_start = start;
                has_doy = true;
            } else if pc == 72 {
                hour = v as int;
                hour_start = start;
            } else if pc == 109 {
                minute = v as int;
                minute_start = start;
            } else if pc == 115 {
                second = v as int;
                second_start = start;
            } else {
                fraction = v;
                fraction_count = count;
            }
            pi = pj;
            continue;
        }
        if pc >= 0x80 {
            if not s.expect_utf8(pattern, pi) { return pattern_parse_failed(s); }
            pi += 1;
            while pi < n and (((pattern[pi] as int) & 0xC0) == 0x80) { pi += 1; }
            continue;
        }
        if not s.expect(pc) { return pattern_parse_failed(s); }
        pi += 1;
    }
    if not s.expect_end() { return pattern_parse_failed(s); }

    const bool needs_date = target == PATTERN_DATE or target == PATTERN_DATETIME
        or target == PATTERN_TIMESTAMP or target == PATTERN_NANO;
    const bool needs_time = target != PATTERN_DATE;
    if needs_date {
        if has_doy {
            int max_doy = 365;
            if is_leap_year_long(year) { max_doy = 366; }
            if doy < 1 or doy > max_doy { return pattern_range_error(doy_start); }
            const long day_number = days_from_civil(year, 1, 1) + (doy as long) - 1;
            const DayParts p = civil_from_days(day_number);
            month = p.month;
            day = p.day;
        } else {
            if month < 1 or month > 12 { return pattern_range_error(month_start); }
            if day < 1 or day > month_length(year, month) {
                return pattern_range_error(day_start);
            }
        }
    }
    if needs_time {
        if hour < 0 or hour > 23 { return pattern_range_error(hour_start); }
        if minute < 0 or minute > 59 { return pattern_range_error(minute_start); }
        if second < 0 or second > 59 { return pattern_range_error(second_start); }
    }
    PatternFields f = PatternFields();
    f.year = year;
    f.month = month;
    f.day = day;
    f.day_of_year = doy;
    f.hour = hour;
    f.minute = minute;
    f.second = second;
    f.fraction = scale_fraction(fraction, fraction_count, max_frac);
    f.frac_unit_digits = max_frac;
    f.offset_seconds = offset_seconds;
    PatternParseOut out = PatternParseOut();
    out.ok = true;
    out.error = DateTimeParseError.Syntax(0);
    out.fields = f;
    out.year_start = year_start;
    return out;
}

private PatternFields pattern_fields_from_micros(long micros) {
    const long epoch_days = floor_div(micros, MICROS_PER_DAY);
    const long time_micros = floor_mod(micros, MICROS_PER_DAY);
    const DayParts p = civil_from_days(epoch_days);
    PatternFields f = PatternFields();
    f.year = p.year;
    f.month = p.month;
    f.day = p.day;
    f.day_of_year = ((epoch_days - days_from_civil(p.year, 1, 1) + 1) as int);
    f.hour = (time_micros / 3600000000) as int;
    f.minute = ((time_micros / 60000000) % 60) as int;
    f.second = ((time_micros / 1000000) % 60) as int;
    f.fraction = time_micros % MICROS_PER_SECOND;
    f.frac_unit_digits = 6;
    return f;
}

#if target_os == TargetOS.Windows {
    private const long FILETIME_1601_TO_1970 = 116444736000000000;
    private extern void GetSystemTimePreciseAsFileTime(long* file_time);

    long realtime_now_ns() {
        long file_time = 0;
        // SAFETY: GetSystemTimePreciseAsFileTime writes one 64-bit FILETIME (100 ns ticks since 1601) through the pointer.
        unsafe { GetSystemTimePreciseAsFileTime(&file_time); }
        const long ticks = checked_sub(file_time, FILETIME_1601_TO_1970);
        const long seconds = floor_div(ticks, 10000000);
        const long remainder = floor_mod(ticks, 10000000);
        return checked_add(checked_mul(seconds, 1000000000), remainder * 100);
    }
}
#elif target_os == TargetOS.Linux {
    private struct Timespec {
        long tv_sec;
        long tv_nsec;
    }

    private const int CLOCK_REALTIME = 0;
    private extern int clock_gettime(int clock_id, Timespec* ts);

    long realtime_now_ns() {
        Timespec ts = Timespec();
        // SAFETY: clock_gettime writes one Timespec value through the pointer for CLOCK_REALTIME.
        unsafe { clock_gettime(CLOCK_REALTIME, &ts); }
        return checked_add(checked_mul(ts.tv_sec, 1000000000), ts.tv_nsec);
    }
}
#elif target_os == TargetOS.MacOS {
    private struct Timespec {
        long tv_sec;
        long tv_nsec;
    }

    private const int CLOCK_REALTIME = 0;
    private extern int clock_gettime(int clock_id, Timespec* ts);

    long realtime_now_ns() {
        Timespec ts = Timespec();
        // SAFETY: clock_gettime writes one Timespec value through the pointer for CLOCK_REALTIME.
        unsafe { clock_gettime(CLOCK_REALTIME, &ts); }
        return checked_add(checked_mul(ts.tv_sec, 1000000000), ts.tv_nsec);
    }
}
#else {
    #error "std.datetime: no realtime clock backend for this target"
}

public const struct UtcOffset {
private:
    int secs;

    private UtcOffset(int raw_seconds) {
        secs = raw_seconds;
    }

public:
    public UtcOffset() {
        secs = 0;
    }

    public static UtcOffset utc() {
        return UtcOffset(0);
    }

    public static UtcOffset from_seconds(int seconds) {
        if seconds < -64800 or seconds > 64800 { throw new DateTimeException(); }
        return UtcOffset(seconds);
    }

    public int seconds() const {
        return secs;
    }

    public static bool operator==(const ref UtcOffset a, const ref UtcOffset b) {
        return a.secs == b.secs;
    }

    public static bool operator!=(const ref UtcOffset a, const ref UtcOffset b) {
        return a.secs != b.secs;
    }
}

public const struct Date : IFormattable {
private:
    int days;

    private Date(int raw_days) {
        days = raw_days;
    }

public:
    public Date() {
        days = 0;
    }

    public static Date from_ymd(int year, int month, int day) {
        if month < 1 or month > 12 { throw new DateTimeException(); }
        if day < 1 or day > month_length(year as long, month) { throw new DateTimeException(); }
        const long epoch_days = days_from_civil(year as long, month, day);
        if epoch_days < INT32_MIN or epoch_days > INT32_MAX { throw new DateTimeException(); }
        return Date(epoch_days as int);
    }

    public static Date from_epoch_days(long days) {
        if days < INT32_MIN or days > INT32_MAX { throw new DateTimeException(); }
        return Date(days as int);
    }

    public long to_epoch_days() const {
        return days as long;
    }

    public int year() const {
        return civil_from_days(days as long).year as int;
    }

    public int month() const {
        return civil_from_days(days as long).month;
    }

    public int day() const {
        return civil_from_days(days as long).day;
    }

    public Weekday weekday() const {
        long t = (days as long) + 3;
        long r = t % 7;
        if r < 0 { r += 7; }
        const int w = (r as int) + 1;
        return w as Weekday;
    }

    public int day_of_year() const {
        const long first = days_from_civil(year() as long, 1, 1);
        return ((days as long) - first + 1) as int;
    }

    public bool is_leap_year() const {
        return is_leap_year_long(year() as long);
    }

    public Date add_days(long delta) const {
        if delta > 4294967296 or delta < -4294967296 { throw new DateTimeException(); }
        const long result = (days as long) + delta;
        if result < INT32_MIN or result > INT32_MAX { throw new DateTimeException(); }
        return Date(result as int);
    }

    public Date add_months(long months) const {
        if months > 100000000000000 or months < -100000000000000 { throw new DateTimeException(); }
        const DayParts p = civil_from_days(days as long);
        const long total = p.year * 12 + ((p.month - 1) as long) + months;
        const long ny = floor_div(total, 12);
        const int nm = ((total - ny * 12) as int) + 1;
        int nd = p.day;
        const int limit = month_length(ny, nm);
        if nd > limit { nd = limit; }
        const long result = days_from_civil(ny, nm, nd);
        if result < INT32_MIN or result > INT32_MAX { throw new DateTimeException(); }
        return Date(result as int);
    }

    public Date add_years(long years) const {
        if years > 100000000000000 or years < -100000000000000 { throw new DateTimeException(); }
        const DayParts p = civil_from_days(days as long);
        const long ny = p.year + years;
        int nd = p.day;
        const int limit = month_length(ny, p.month);
        if nd > limit { nd = limit; }
        const long result = days_from_civil(ny, p.month, nd);
        if result < INT32_MIN or result > INT32_MAX { throw new DateTimeException(); }
        return Date(result as int);
    }

    public static Date operator+(Date d, long days) {
        return d.add_days(days);
    }

    public static Date operator-(Date d, long days) {
        if days > 4294967296 or days < -4294967296 { throw new DateTimeException(); }
        return d.add_days(0 - days);
    }

    public long days_to(Date other) const {
        return (other.days as long) - (days as long);
    }

    public long seconds_to(Date other) const {
        return days_to(other) * 86400;
    }

    public double years_to(Date other) const {
        return (days_to(other) as double) / 365.2425;
    }

    public static bool operator==(const ref Date a, const ref Date b) {
        return a.days == b.days;
    }

    public static bool operator!=(const ref Date a, const ref Date b) {
        return a.days != b.days;
    }

    public static bool operator<(const ref Date a, const ref Date b) {
        return a.days < b.days;
    }

    public static bool operator<=(const ref Date a, const ref Date b) {
        return a.days <= b.days;
    }

    public static bool operator>(const ref Date a, const ref Date b) {
        return a.days > b.days;
    }

    public static bool operator>=(const ref Date a, const ref Date b) {
        return a.days >= b.days;
    }

    public static Result<Date, DateTimeParseError> parse(String text) {
        Scan s = Scan(text);
        if not s.read_date() or not s.expect_end() {
            return Err(parse_error_from(s));
        }
        const long epoch_days = days_from_civil(s.year, s.month as int, s.day as int);
        if epoch_days < INT32_MIN or epoch_days > INT32_MAX {
            s.fail_range(s.date_year_start);
            return Err(DateTimeParseError.Range(s.date_year_start));
        }
        return Ok(Date(epoch_days as int));
    }

    public static Result<Date, DateTimeParseError> parse(String text, String pattern) {
        PatternParseOut out = pattern_parse_fields(text, pattern, PATTERN_DATE);
        if not out.ok { return Err(out.error); }
        const PatternFields f = out.fields;
        const long epoch_days = days_from_civil(f.year, f.month, f.day);
        if epoch_days < INT32_MIN or epoch_days > INT32_MAX {
            return Err(DateTimeParseError.Range(out.year_start));
        }
        return Ok(Date(epoch_days as int));
    }

    public String to_iso8601() const {
        StringBuilder sb = StringBuilder();
        append_date_fields(sb, civil_from_days(days as long));
        return sb.to_string();
    }

    public String to_string() const {
        return to_iso8601();
    }

    public String to_string(String pattern) const {
        const DayParts parts = civil_from_days(days as long);
        PatternFields f = PatternFields();
        f.year = parts.year;
        f.month = parts.month;
        f.day = parts.day;
        f.day_of_year = day_of_year();
        f.frac_unit_digits = 6;
        return pattern_format(pattern, FIELD_DATE, f);
    }
}

public const struct Time : IFormattable {
private:
    long micros;

    private Time(long raw_micros) {
        micros = raw_micros;
    }

public:
    public Time() {
        micros = 0;
    }

    public static Time from_hms(int hour, int minute, int second, int microsecond = 0) {
        if hour < 0 or hour > 23 { throw new DateTimeException(); }
        if minute < 0 or minute > 59 { throw new DateTimeException(); }
        if second < 0 or second > 59 { throw new DateTimeException(); }
        if microsecond < 0 or microsecond > 999999 { throw new DateTimeException(); }
        const long total = (((hour as long) * 60 + (minute as long)) * 60 + (second as long)) * MICROS_PER_SECOND + (microsecond as long);
        return Time(total);
    }

    public static Time from_microseconds(long micros) {
        if micros < 0 or micros >= MICROS_PER_DAY { throw new DateTimeException(); }
        return Time(micros);
    }

    public int hour() const {
        return (micros / 3600000000) as int;
    }

    public int minute() const {
        return ((micros / 60000000) % 60) as int;
    }

    public int second() const {
        return ((micros / 1000000) % 60) as int;
    }

    public int microsecond() const {
        return (micros % 1000000) as int;
    }

    public long to_microseconds() const {
        return micros;
    }

    public static bool operator==(const ref Time a, const ref Time b) {
        return a.micros == b.micros;
    }

    public static bool operator!=(const ref Time a, const ref Time b) {
        return a.micros != b.micros;
    }

    public static bool operator<(const ref Time a, const ref Time b) {
        return a.micros < b.micros;
    }

    public static bool operator<=(const ref Time a, const ref Time b) {
        return a.micros <= b.micros;
    }

    public static bool operator>(const ref Time a, const ref Time b) {
        return a.micros > b.micros;
    }

    public static bool operator>=(const ref Time a, const ref Time b) {
        return a.micros >= b.micros;
    }

    public static Result<Time, DateTimeParseError> parse(String text) {
        Scan s = Scan(text);
        if not s.read_time(6) or not s.expect_end() {
            return Err(parse_error_from(s));
        }
        const long subsec = scale_fraction(s.fraction, s.fraction_digits, 6);
        const long total = ((s.hour * 60 + s.minute) * 60 + s.second) * MICROS_PER_SECOND + subsec;
        return Ok(Time(total));
    }

    public static Result<Time, DateTimeParseError> parse(String text, String pattern) {
        PatternParseOut out = pattern_parse_fields(text, pattern, PATTERN_TIME);
        if not out.ok { return Err(out.error); }
        const PatternFields f = out.fields;
        const long total = (((f.hour as long) * 60 + (f.minute as long)) * 60
            + (f.second as long)) * MICROS_PER_SECOND + f.fraction;
        return Ok(Time(total));
    }

    public String to_iso8601() const {
        StringBuilder sb = StringBuilder();
        append_time_fields(sb, micros, 6);
        return sb.to_string();
    }

    public String to_string() const {
        return to_iso8601();
    }

    public String to_string(String pattern) const {
        PatternFields f = PatternFields();
        f.hour = hour();
        f.minute = minute();
        f.second = second();
        f.fraction = micros % MICROS_PER_SECOND;
        f.frac_unit_digits = 6;
        return pattern_format(pattern, FIELD_TIME, f);
    }
}

public const struct DateTime : IFormattable {
private:
    long micros;

    private DateTime(long raw_micros) {
        micros = raw_micros;
    }

public:
    public DateTime() {
        micros = 0;
    }

    public DateTime(Date date, Time time) {
        micros = micros_from_day_and_time(date.to_epoch_days(), time.to_microseconds());
    }

    public static DateTime from_epoch_microseconds(long micros) {
        return DateTime(micros);
    }

    public static DateTime from_ymd_hms(int year, int month, int day, int hour = 0, int minute = 0, int second = 0, int microsecond = 0) {
        validate_civil_fields(year as long, month, day, hour, minute, second, microsecond);
        const MicrosOut out = civil_to_micros(year as long, month, day, hour, minute, second, microsecond as long);
        if not out.ok { throw new DateTimeException(); }
        return DateTime(out.micros);
    }

    public long epoch_microseconds() const {
        return micros;
    }

    public Date date() const {
        return Date.from_epoch_days(floor_div(micros, MICROS_PER_DAY));
    }

    public Time time() const {
        return Time.from_microseconds(floor_mod(micros, MICROS_PER_DAY));
    }

    public int year() const {
        return civil_from_days(floor_div(micros, MICROS_PER_DAY)).year as int;
    }

    public int month() const {
        return civil_from_days(floor_div(micros, MICROS_PER_DAY)).month;
    }

    public int day() const {
        return civil_from_days(floor_div(micros, MICROS_PER_DAY)).day;
    }

    public int hour() const {
        return (floor_mod(micros, MICROS_PER_DAY) / 3600000000) as int;
    }

    public int minute() const {
        return ((floor_mod(micros, MICROS_PER_DAY) / 60000000) % 60) as int;
    }

    public int second() const {
        return ((floor_mod(micros, MICROS_PER_DAY) / 1000000) % 60) as int;
    }

    public int microsecond() const {
        return (floor_mod(micros, MICROS_PER_DAY) % 1000000) as int;
    }

    public Weekday weekday() const {
        return date().weekday();
    }

    public int day_of_year() const {
        return date().day_of_year();
    }

    public bool is_leap_year() const {
        return date().is_leap_year();
    }

    public DateTime add_days(long days) const {
        if days > 213503982 or days < -213503982 { throw new DateTimeException(); }
        const long old_days = floor_div(micros, MICROS_PER_DAY);
        const long old_rem = floor_mod(micros, MICROS_PER_DAY);
        return DateTime(micros_from_day_and_time(old_days + days, old_rem));
    }

    public DateTime add_months(long months) const {
        const Date shifted = date().add_months(months);
        return DateTime(shifted, time());
    }

    public DateTime add_years(long years) const {
        const Date shifted = date().add_years(years);
        return DateTime(shifted, time());
    }

    public static DateTime operator+(DateTime dt, Duration d) {
        return DateTime(checked_add(dt.micros, duration_micros_rounded(d)));
    }

    public static DateTime operator-(DateTime dt, Duration d) {
        return DateTime(checked_sub(dt.micros, duration_micros_rounded(d)));
    }

    public static Duration operator-(DateTime a, DateTime b) {
        return duration_from_micros_diff(a.micros, b.micros);
    }

    public static bool operator==(const ref DateTime a, const ref DateTime b) {
        return a.micros == b.micros;
    }

    public static bool operator!=(const ref DateTime a, const ref DateTime b) {
        return a.micros != b.micros;
    }

    public static bool operator<(const ref DateTime a, const ref DateTime b) {
        return a.micros < b.micros;
    }

    public static bool operator<=(const ref DateTime a, const ref DateTime b) {
        return a.micros <= b.micros;
    }

    public static bool operator>(const ref DateTime a, const ref DateTime b) {
        return a.micros > b.micros;
    }

    public static bool operator>=(const ref DateTime a, const ref DateTime b) {
        return a.micros >= b.micros;
    }

    public long seconds_to(DateTime other) const {
        return trunc_seconds_between(
            floor_div(micros, MICROS_PER_SECOND), floor_mod(micros, MICROS_PER_SECOND),
            floor_div(other.micros, MICROS_PER_SECOND), floor_mod(other.micros, MICROS_PER_SECOND));
    }

    public double days_to(DateTime other) const {
        return span_days(micros, other.micros, MICROS_PER_DAY);
    }

    public double years_to(DateTime other) const {
        return days_to(other) / 365.2425;
    }

    public Timestamp to_timestamp(UtcOffset offset) const {
        const long offset_micros = (offset.seconds() as long) * MICROS_PER_SECOND;
        return Timestamp.from_unix_microseconds(checked_sub(micros, offset_micros));
    }

    public Timestamp to_utc_timestamp() const {
        return Timestamp.from_unix_microseconds(micros);
    }

    public static Result<DateTime, DateTimeParseError> parse(String text) {
        Scan s = Scan(text);
        if not s.read_date() {
            return Err(parse_error_from(s));
        }
        if not s.expect(84) {
            return Err(parse_error_from(s));
        }
        if not s.read_time(6) or not s.expect_end() {
            return Err(parse_error_from(s));
        }
        const long subsec = scale_fraction(s.fraction, s.fraction_digits, 6);
        const MicrosOut out = civil_to_micros(s.year, s.month as int, s.day as int,
            s.hour as int, s.minute as int, s.second as int, subsec);
        if not out.ok {
            return Err(DateTimeParseError.Range(s.date_year_start));
        }
        return Ok(DateTime(out.micros));
    }

    public static Result<DateTime, DateTimeParseError> parse(String text, String pattern) {
        PatternParseOut out = pattern_parse_fields(text, pattern, PATTERN_DATETIME);
        if not out.ok { return Err(out.error); }
        const PatternFields f = out.fields;
        const MicrosOut m = civil_to_micros(f.year, f.month, f.day,
            f.hour, f.minute, f.second, f.fraction);
        if not m.ok {
            return Err(DateTimeParseError.Range(out.year_start));
        }
        return Ok(DateTime(m.micros));
    }

    public String to_iso8601() const {
        const long epoch_days = floor_div(micros, MICROS_PER_DAY);
        const long time_micros = floor_mod(micros, MICROS_PER_DAY);
        StringBuilder sb = StringBuilder();
        append_date_fields(sb, civil_from_days(epoch_days));
        sb.append_char('T');
        append_time_fields(sb, time_micros, 6);
        return sb.to_string();
    }

    public String to_string() const {
        return to_iso8601();
    }

    public String to_string(String pattern) const {
        const PatternFields f = pattern_fields_from_micros(micros);
        return pattern_format(pattern, FIELD_DATE | FIELD_TIME, f);
    }
}

public const struct Timestamp : IFormattable {
private:
    long micros;

    private Timestamp(long raw_micros) {
        micros = raw_micros;
    }

public:
    public Timestamp() {
        micros = 0;
    }

    public static Timestamp now() {
        return Timestamp(floor_div(realtime_now_ns(), 1000));
    }

    public static Timestamp from_unix_microseconds(long micros) {
        return Timestamp(micros);
    }

    public static Timestamp from_unix_seconds(long seconds) {
        return Timestamp(checked_mul(seconds, MICROS_PER_SECOND));
    }

    public long unix_microseconds() const {
        return micros;
    }

    public long unix_seconds() const {
        return floor_div(micros, MICROS_PER_SECOND);
    }

    public int subsec_microseconds() const {
        return floor_mod(micros, MICROS_PER_SECOND) as int;
    }

    public Timestamp add(Duration d) const {
        return Timestamp(checked_add(micros, duration_micros_rounded(d)));
    }

    public Timestamp sub(Duration d) const {
        return Timestamp(checked_sub(micros, duration_micros_rounded(d)));
    }

    public static Timestamp operator+(Timestamp t, Duration d) {
        return t.add(d);
    }

    public static Timestamp operator-(Timestamp t, Duration d) {
        return t.sub(d);
    }

    public static Duration operator-(Timestamp a, Timestamp b) {
        return duration_from_micros_diff(a.micros, b.micros);
    }

    public static bool operator==(const ref Timestamp a, const ref Timestamp b) {
        return a.micros == b.micros;
    }

    public static bool operator!=(const ref Timestamp a, const ref Timestamp b) {
        return a.micros != b.micros;
    }

    public static bool operator<(const ref Timestamp a, const ref Timestamp b) {
        return a.micros < b.micros;
    }

    public static bool operator<=(const ref Timestamp a, const ref Timestamp b) {
        return a.micros <= b.micros;
    }

    public static bool operator>(const ref Timestamp a, const ref Timestamp b) {
        return a.micros > b.micros;
    }

    public static bool operator>=(const ref Timestamp a, const ref Timestamp b) {
        return a.micros >= b.micros;
    }

    public long seconds_to(Timestamp other) const {
        return trunc_seconds_between(
            floor_div(micros, MICROS_PER_SECOND), floor_mod(micros, MICROS_PER_SECOND),
            floor_div(other.micros, MICROS_PER_SECOND), floor_mod(other.micros, MICROS_PER_SECOND));
    }

    public double days_to(Timestamp other) const {
        return span_days(micros, other.micros, MICROS_PER_DAY);
    }

    public double years_to(Timestamp other) const {
        return days_to(other) / 365.2425;
    }

    public DateTime to_utc_datetime() const {
        return DateTime.from_epoch_microseconds(micros);
    }

    public DateTime to_datetime(UtcOffset offset) const {
        const long offset_micros = (offset.seconds() as long) * MICROS_PER_SECOND;
        return DateTime.from_epoch_microseconds(checked_add(micros, offset_micros));
    }

    public static Result<Timestamp, DateTimeParseError> parse(String text) {
        Scan s = Scan(text);
        if not s.read_date() {
            return Err(parse_error_from(s));
        }
        if not s.expect(84) {
            return Err(parse_error_from(s));
        }
        if not s.read_time(6) or not s.read_zone() or not s.expect_end() {
            return Err(parse_error_from(s));
        }
        const long subsec = scale_fraction(s.fraction, s.fraction_digits, 6);
        const MicrosOut out = civil_to_micros(s.year, s.month as int, s.day as int,
            s.hour as int, s.minute as int, s.second as int, subsec);
        if not out.ok {
            return Err(DateTimeParseError.Range(s.date_year_start));
        }
        const long offset_micros = s.offset_seconds * MICROS_PER_SECOND;
        if offset_micros >= 0 and out.micros < INT64_MIN + offset_micros {
            return Err(DateTimeParseError.Range(s.date_year_start));
        }
        if offset_micros < 0 and out.micros > INT64_MAX + offset_micros {
            return Err(DateTimeParseError.Range(s.date_year_start));
        }
        return Ok(Timestamp(out.micros - offset_micros));
    }

    public static Result<Timestamp, DateTimeParseError> parse(String text, String pattern) {
        PatternParseOut out = pattern_parse_fields(text, pattern, PATTERN_TIMESTAMP);
        if not out.ok { return Err(out.error); }
        const PatternFields f = out.fields;
        const MicrosOut m = civil_to_micros(f.year, f.month, f.day,
            f.hour, f.minute, f.second, f.fraction);
        if not m.ok {
            return Err(DateTimeParseError.Range(out.year_start));
        }
        const long offset_micros = f.offset_seconds * MICROS_PER_SECOND;
        if offset_micros >= 0 and m.micros < INT64_MIN + offset_micros {
            return Err(DateTimeParseError.Range(out.year_start));
        }
        if offset_micros < 0 and m.micros > INT64_MAX + offset_micros {
            return Err(DateTimeParseError.Range(out.year_start));
        }
        return Ok(Timestamp(m.micros - offset_micros));
    }

    public String to_iso8601() const {
        return to_iso8601(UtcOffset.utc());
    }

    public String to_iso8601(UtcOffset offset) const {
        const long shifted = to_datetime(offset).epoch_microseconds();
        const long epoch_days = floor_div(shifted, MICROS_PER_DAY);
        const long time_micros = floor_mod(shifted, MICROS_PER_DAY);
        StringBuilder sb = StringBuilder();
        append_date_fields(sb, civil_from_days(epoch_days));
        sb.append_char('T');
        append_time_fields(sb, time_micros, 6);
        sb.append(format_offset_suffix(offset.seconds()));
        return sb.to_string();
    }

    public String to_string() const {
        return to_iso8601();
    }

    public String to_string(String pattern) const {
        return to_string(pattern, UtcOffset.utc());
    }

    public String to_string(String pattern, UtcOffset offset) const {
        const DateTime dt = to_datetime(offset);
        PatternFields f = pattern_fields_from_micros(dt.epoch_microseconds());
        f.offset_seconds = offset.seconds();
        return pattern_format(pattern, FIELD_ALL, f);
    }

    public NanoTimestamp to_nano_timestamp() const {
        if micros > MAX_DURATION_MICROS or micros < -MAX_DURATION_MICROS { throw ArithmeticException(); }
        return NanoTimestamp.from_unix_nanoseconds(micros * 1000);
    }
}

public const struct NanoTimestamp : IFormattable {
private:
    long nanos;

    private NanoTimestamp(long raw_nanos) {
        nanos = raw_nanos;
    }

public:
    public NanoTimestamp() {
        nanos = 0;
    }

    public static NanoTimestamp now() {
        return NanoTimestamp(realtime_now_ns());
    }

    public static NanoTimestamp from_unix_nanoseconds(long nanos) {
        return NanoTimestamp(nanos);
    }

    public static NanoTimestamp from_unix_seconds(long seconds) {
        return NanoTimestamp(checked_mul(seconds, NANOS_PER_SECOND));
    }

    public long unix_nanoseconds() const {
        return nanos;
    }

    public long unix_seconds() const {
        return floor_div(nanos, NANOS_PER_SECOND);
    }

    public int subsec_nanoseconds() const {
        return floor_mod(nanos, NANOS_PER_SECOND) as int;
    }

    public Timestamp to_timestamp() const {
        return Timestamp.from_unix_microseconds(floor_div(nanos, 1000));
    }

    public static NanoTimestamp operator+(NanoTimestamp t, Duration d) {
        return NanoTimestamp(checked_add(t.nanos, d.as_nanoseconds()));
    }

    public static NanoTimestamp operator-(NanoTimestamp t, Duration d) {
        return NanoTimestamp(checked_sub(t.nanos, d.as_nanoseconds()));
    }

    public static Duration operator-(NanoTimestamp a, NanoTimestamp b) {
        return duration_from_nanos_diff(a.nanos, b.nanos);
    }

    public static bool operator==(const ref NanoTimestamp a, const ref NanoTimestamp b) {
        return a.nanos == b.nanos;
    }

    public static bool operator!=(const ref NanoTimestamp a, const ref NanoTimestamp b) {
        return a.nanos != b.nanos;
    }

    public static bool operator<(const ref NanoTimestamp a, const ref NanoTimestamp b) {
        return a.nanos < b.nanos;
    }

    public static bool operator<=(const ref NanoTimestamp a, const ref NanoTimestamp b) {
        return a.nanos <= b.nanos;
    }

    public static bool operator>(const ref NanoTimestamp a, const ref NanoTimestamp b) {
        return a.nanos > b.nanos;
    }

    public static bool operator>=(const ref NanoTimestamp a, const ref NanoTimestamp b) {
        return a.nanos >= b.nanos;
    }

    public long seconds_to(NanoTimestamp other) const {
        return trunc_seconds_between(
            floor_div(nanos, NANOS_PER_SECOND), floor_mod(nanos, NANOS_PER_SECOND),
            floor_div(other.nanos, NANOS_PER_SECOND), floor_mod(other.nanos, NANOS_PER_SECOND));
    }

    public double days_to(NanoTimestamp other) const {
        return span_days(nanos, other.nanos, NANOS_PER_DAY);
    }

    public double years_to(NanoTimestamp other) const {
        return days_to(other) / 365.2425;
    }

    public static Result<NanoTimestamp, DateTimeParseError> parse(String text) {
        Scan s = Scan(text);
        if not s.read_date() {
            return Err(parse_error_from(s));
        }
        if not s.expect(84) {
            return Err(parse_error_from(s));
        }
        if not s.read_time(9) or not s.read_zone() or not s.expect_end() {
            return Err(parse_error_from(s));
        }
        const long subsec = scale_fraction(s.fraction, s.fraction_digits, 9);
        const NanosOut out = civil_to_nanos(s.year, s.month as int, s.day as int,
            s.hour as int, s.minute as int, s.second as int, subsec);
        if not out.ok {
            return Err(DateTimeParseError.Range(s.date_year_start));
        }
        const long offset_nanos = s.offset_seconds * NANOS_PER_SECOND;
        if offset_nanos >= 0 and out.nanos < INT64_MIN + offset_nanos {
            return Err(DateTimeParseError.Range(s.date_year_start));
        }
        if offset_nanos < 0 and out.nanos > INT64_MAX + offset_nanos {
            return Err(DateTimeParseError.Range(s.date_year_start));
        }
        return Ok(NanoTimestamp(out.nanos - offset_nanos));
    }

    public static Result<NanoTimestamp, DateTimeParseError> parse(String text, String pattern) {
        PatternParseOut out = pattern_parse_fields(text, pattern, PATTERN_NANO);
        if not out.ok { return Err(out.error); }
        const PatternFields f = out.fields;
        const NanosOut n = civil_to_nanos(f.year, f.month, f.day,
            f.hour, f.minute, f.second, f.fraction);
        if not n.ok {
            return Err(DateTimeParseError.Range(out.year_start));
        }
        const long offset_nanos = f.offset_seconds * NANOS_PER_SECOND;
        if offset_nanos >= 0 and n.nanos < INT64_MIN + offset_nanos {
            return Err(DateTimeParseError.Range(out.year_start));
        }
        if offset_nanos < 0 and n.nanos > INT64_MAX + offset_nanos {
            return Err(DateTimeParseError.Range(out.year_start));
        }
        return Ok(NanoTimestamp(n.nanos - offset_nanos));
    }

    public String to_iso8601() const {
        const long epoch_days = floor_div(nanos, NANOS_PER_DAY);
        const long time_nanos = floor_mod(nanos, NANOS_PER_DAY);
        StringBuilder sb = StringBuilder();
        append_date_fields(sb, civil_from_days(epoch_days));
        sb.append_char('T');
        append_time_nanos(sb, time_nanos);
        sb.append_char('Z');
        return sb.to_string();
    }

    public String to_string() const {
        return to_iso8601();
    }

    public String to_string(String pattern) const {
        const long epoch_days = floor_div(nanos, NANOS_PER_DAY);
        const long time_nanos = floor_mod(nanos, NANOS_PER_DAY);
        const DayParts p = civil_from_days(epoch_days);
        PatternFields f = PatternFields();
        f.year = p.year;
        f.month = p.month;
        f.day = p.day;
        f.day_of_year = ((epoch_days - days_from_civil(p.year, 1, 1) + 1) as int);
        f.hour = (time_nanos / 3600000000000) as int;
        f.minute = ((time_nanos / 60000000000) % 60) as int;
        f.second = ((time_nanos / 1000000000) % 60) as int;
        f.fraction = time_nanos % NANOS_PER_SECOND;
        f.frac_unit_digits = 9;
        return pattern_format(pattern, FIELD_ALL, f);
    }
}
