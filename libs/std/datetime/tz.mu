// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.comptime;
use std.datetime;
use std.datetime.tz.data;
use std.string;
use cstd.defs;
use cstd.stdio;

// std.datetime.tz — named IANA time zones, transition tables, future POSIX
// footer rules, system local-zone resolution, and DST-aware conversions.
// See spec/lib_spec/timezone-api.md.

private const long INT64_MAX = 9223372036854775807;
private const long INT64_MIN = -9223372036854775807 - 1;
private const int NO_FUTURE_RULE = 65535;

public variant LocalDatetimeError {
    Nonexistent;
    Ambiguous Timestamp, Timestamp;
}

public extend LocalDatetimeError {
    String to_string() const {
        return this.describe();
    }

    String describe() const {
        return match this {
            LocalDatetimeError.Nonexistent: "local date-time does not exist";
            LocalDatetimeError.Ambiguous(earlier, later):
                f"local date-time is ambiguous between {earlier} and {later}";
        };
    }
}

public const struct TimeZoneParseError : IFormattable {
    public const String id;

    public String describe() const {
        return f"unknown time zone '{id}'";
    }

    public String to_string() const {
        return this.describe();
    }
}

private struct ZoneInfo {
    int name_offset;
    int name_length;
    int initial_type;
    int type_start;
    int type_count;
    int future_rule_index;
    int transition_start;
    int transition_count;
}

private struct FutureRule {
    int std_offset;
    int dst_offset;
    bool has_dst;
    int start_month;
    int start_week;
    int start_weekday;
    int start_time;
    int end_month;
    int end_week;
    int end_weekday;
    int end_time;
}

private struct ZoneState {
    int offset;
    bool dst;
}

private struct OffsetList {
    int[] values;
    isize count;
}

private isize __zone_table() { return tz_u32(36) as isize; }
private isize __alias_table() { return tz_u32(40) as isize; }
private isize __type_table() { return tz_u32(44) as isize; }
private isize __transition_table() { return tz_u32(48) as isize; }
private isize __future_table() { return tz_u32(52) as isize; }
private isize __windows_table() { return tz_u32(56) as isize; }
private isize __string_pool() { return tz_u32(28) as isize; }

private int __zone_count() { return tz_u32(8); }
private int __alias_count() { return tz_u32(12); }
private int __type_count() { return tz_u32(16); }
private int __transition_count() { return tz_u32(20); }
private int __future_count() { return tz_u32(24); }
private int __windows_count() { return tz_u32(60); }

private void __ensure_header() {
    if tz_u8(0) != 77 or tz_u8(1) != 84 or tz_u8(2) != 90 or tz_u8(3) != 49 {
        throw InvalidOperationException();
    }
    if tz_u32(4) != 1 { throw InvalidOperationException(); }
    if tz_u32(72) as isize != TZDATA.length() as isize { throw InvalidOperationException(); }
}

private isize __zone_record(int index) {
    __ensure_header();
    const int count = __zone_count();
    if index < 0 or index >= count { throw InvalidOperationException(); }
    return __zone_table() + (index as isize) * 32;
}

private isize __alias_record(int index) {
    __ensure_header();
    const int count = __alias_count();
    if index < 0 or index >= count { throw InvalidOperationException(); }
    return __alias_table() + (index as isize) * 12;
}

private isize __windows_record(int index) {
    __ensure_header();
    const int count = __windows_count();
    if index < 0 or index >= count { throw InvalidOperationException(); }
    return __windows_table() + (index as isize) * 12;
}

private ZoneInfo __zone_info(int index) {
    const isize record = __zone_record(index);
    ZoneInfo info = ZoneInfo();
    info.name_offset = tz_u32(record);
    info.name_length = tz_u16(record + 4);
    info.initial_type = tz_u16(record + 6);
    info.type_start = tz_u32(record + 8);
    info.type_count = tz_u16(record + 12);
    info.future_rule_index = tz_u16(record + 14);
    info.transition_start = tz_u32(record + 16);
    info.transition_count = tz_u32(record + 20);
    const int total_types = __type_count();
    const int total_transitions = __transition_count();
    if info.type_count < 0 or info.type_start < 0 or
       info.type_start > total_types - info.type_count {
        throw InvalidOperationException();
    }
    if info.transition_count < 0 or info.transition_start < 0 or
       info.transition_start > total_transitions - info.transition_count {
        throw InvalidOperationException();
    }
    if info.initial_type < 0 or info.initial_type >= info.type_count {
        throw InvalidOperationException();
    }
    if info.future_rule_index != NO_FUTURE_RULE {
        if info.future_rule_index < 0 or info.future_rule_index >= __future_count() {
            throw InvalidOperationException();
        }
    }
    return info;
}

private isize __type_record(const ref ZoneInfo info, int local_index) {
    if local_index < 0 or local_index >= info.type_count { throw InvalidOperationException(); }
    return __type_table() + ((info.type_start + local_index) as isize) * 12;
}

private int __type_offset(const ref ZoneInfo info, int local_index) {
    return tz_i32(__type_record(info, local_index));
}

private bool __type_is_dst(const ref ZoneInfo info, int local_index) {
    const isize record = __type_record(info, local_index);
    return tz_u8(record + 10) != 0;
}

private isize __transition_record(const ref ZoneInfo info, int local_index) {
    if local_index < 0 or local_index >= info.transition_count {
        throw InvalidOperationException();
    }
    return __transition_table() + ((info.transition_start + local_index) as isize) * 10;
}

private long __transition_at(const ref ZoneInfo info, int local_index) {
    return tz_i64(__transition_record(info, local_index));
}

private int __transition_type(const ref ZoneInfo info, int local_index) {
    const int type_index = tz_u16(__transition_record(info, local_index) + 8);
    if type_index < 0 or type_index >= info.type_count { throw InvalidOperationException(); }
    return type_index;
}

private FutureRule __future_rule(const ref ZoneInfo info) {
    if info.future_rule_index == NO_FUTURE_RULE { throw InvalidOperationException(); }
    const isize record = __future_table() + (info.future_rule_index as isize) * 32;
    FutureRule rule = FutureRule();
    rule.std_offset = tz_i32(record);
    rule.dst_offset = tz_i32(record + 4);
    rule.has_dst = tz_u8(record + 8) != 0;
    rule.start_month = tz_u8(record + 9);
    rule.start_week = tz_u8(record + 10);
    rule.start_weekday = tz_u8(record + 11);
    rule.start_time = tz_i32(record + 12);
    rule.end_month = tz_u8(record + 16);
    rule.end_week = tz_u8(record + 17);
    rule.end_weekday = tz_u8(record + 18);
    rule.end_time = tz_i32(record + 20);
    return rule;
}

private String __pool_string(int offset, int length) {
    return tz_string(__string_pool() + (offset as isize), length as isize);
}

private int __compare_table_name(const ref String text, int pool_offset, int length) {
    const isize count = length as isize;
    const isize total = text.length();
    isize common = total;
    if count < common { common = count; }
    for i in 0..common {
        const int left = text[i] as int;
        const int right = tz_u8(__string_pool() + (pool_offset as isize) + i) as int;
        if left < right { return -1; }
        if left > right { return 1; }
    }
    if total < count { return -1; }
    if total > count { return 1; }
    return 0;
}

private int __find_zone(const ref String id) {
    __ensure_header();
    isize lo = 0;
    isize hi = __zone_count() as isize;
    while lo < hi {
        const isize mid = (lo + hi) / 2;
        const isize record = __zone_table() + mid * 32;
        const int name_offset = tz_u32(record);
        const int name_length = tz_u16(record + 4);
        const int order = __compare_table_name(id, name_offset, name_length);
        if order == 0 { return mid as int; }
        if order < 0 { hi = mid; } else { lo = mid + 1; }
    }
    return -1;
}

private int __find_alias(const ref String id) {
    __ensure_header();
    isize lo = 0;
    isize hi = __alias_count() as isize;
    while lo < hi {
        const isize mid = (lo + hi) / 2;
        const isize record = __alias_table() + mid * 12;
        const int name_offset = tz_u32(record);
        const int name_length = tz_u16(record + 4);
        const int order = __compare_table_name(id, name_offset, name_length);
        if order == 0 {
            const int zone_index = tz_u32(record + 8);
            if zone_index < 0 or zone_index >= __zone_count() {
                throw InvalidOperationException();
            }
            return zone_index;
        }
        if order < 0 { hi = mid; } else { lo = mid + 1; }
    }
    return -1;
}

// Future rule: nth weekday of the month (week 5 = last), then epoch seconds of
// that local civil day plus the rule's local seconds-of-day.
private long __rule_local_seconds(int year, int month, int week, int weekday,
                                  int local_time) {
    const Date first = Date.from_ymd(year, month, 1);
    const int first_iso = first.weekday() as int;
    int target = weekday;
    if target == 0 { target = 7; }
    int day = 1 + ((target - first_iso + 7) % 7) + (week - 1) * 7;
    const long month_days = first.days_to(first.add_months(1));
    if week == 5 and (day as long) > month_days { day -= 7; }
    const Date target_date = Date.from_ymd(year, month, day);
    return target_date.to_epoch_days() * 86400 + (local_time as long);
}

private bool __future_is_dst(const ref FutureRule rule, Timestamp t) {
    if not rule.has_dst { return false; }
    const int year = t.to_utc_datetime().year();
    const long start_local = __rule_local_seconds(year, rule.start_month,
                                                  rule.start_week,
                                                  rule.start_weekday,
                                                  rule.start_time);
    const long end_local = __rule_local_seconds(year, rule.end_month,
                                                rule.end_week,
                                                rule.end_weekday,
                                                rule.end_time);
    const long start_utc = start_local - (rule.std_offset as long);
    const long end_utc = end_local - (rule.dst_offset as long);
    const long tsec = t.unix_seconds();
    if start_utc < end_utc {
        return tsec >= start_utc and tsec < end_utc;
    }
    return tsec >= start_utc or tsec < end_utc;
}

private ZoneState __future_state(const ref FutureRule rule, Timestamp t) {
    ZoneState state = ZoneState();
    if rule.has_dst and __future_is_dst(rule, t) {
        state.offset = rule.dst_offset;
        state.dst = true;
    } else {
        state.offset = rule.std_offset;
        state.dst = false;
    }
    return state;
}

private ZoneState __type_state(const ref ZoneInfo info, int local_index) {
    ZoneState state = ZoneState();
    state.offset = __type_offset(info, local_index);
    state.dst = __type_is_dst(info, local_index);
    return state;
}

private ZoneState __zone_state(int index, Timestamp t) {
    const ZoneInfo info = __zone_info(index);
    const long tsec = t.unix_seconds();
    if info.transition_count == 0 {
        if info.future_rule_index != NO_FUTURE_RULE {
            const FutureRule rule = __future_rule(info);
            return __future_state(rule, t);
        }
        return __type_state(info, info.initial_type);
    }
    // Last transition with at_sec <= t; `tsec` is the floor of t in seconds.
    isize lo = 0;
    isize hi = info.transition_count as isize;
    while lo < hi {
        const isize mid = (lo + hi) / 2;
        if __transition_at(info, mid as int) <= tsec {
            lo = mid + 1;
        } else {
            hi = mid;
        }
    }
    const int found = (lo as int) - 1;
    if found < 0 { return __type_state(info, info.initial_type); }
    if info.future_rule_index != NO_FUTURE_RULE and
       found == info.transition_count - 1 and
       tsec > __transition_at(info, found) {
        const FutureRule rule = __future_rule(info);
        return __future_state(rule, t);
    }
    return __type_state(info, __transition_type(info, found));
}

private OffsetList __candidate_offsets(const ref ZoneInfo info) {
    int[] values = new int[info.type_count + 2];
    isize count = 0;
    for i in 0..info.type_count {
        const int offset = __type_offset(info, i);
        bool seen = false;
        for j in 0..count {
            if values[j] == offset { seen = true; break; }
        }
        if not seen {
            values[count] = offset;
            count += 1;
        }
    }
    if info.future_rule_index != NO_FUTURE_RULE {
        const FutureRule rule = __future_rule(info);
        bool seen = false;
        for j in 0..count {
            if values[j] == rule.std_offset { seen = true; break; }
        }
        if not seen {
            values[count] = rule.std_offset;
            count += 1;
        }
        if rule.has_dst {
            seen = false;
            for j in 0..count {
                if values[j] == rule.dst_offset { seen = true; break; }
            }
            if not seen {
                values[count] = rule.dst_offset;
                count += 1;
            }
        }
    }
    return OffsetList(values = values, count = count);
}

private Option<Timestamp> __candidate_timestamp(long local_micros, int offset_seconds) {
    const long delta = (offset_seconds as long) * 1000000;
    if delta > 0 and local_micros < INT64_MIN + delta { return None; }
    if delta < 0 and local_micros > INT64_MAX + delta { return None; }
    return Some(Timestamp.from_unix_microseconds(local_micros - delta));
}

public const struct TimeZone {
private:
    int index;

    private TimeZone(int zone_index) {
        index = zone_index;
    }

public:
    public TimeZone() {
        index = -1;
    }

    public static Result<TimeZone, TimeZoneParseError> parse(String id) {
        const int zone = __find_zone(id);
        if zone >= 0 { return Ok(TimeZone(zone)); }
        const int alias_zone = __find_alias(id);
        if alias_zone >= 0 { return Ok(TimeZone(alias_zone)); }
        return Err(TimeZoneParseError(id = move id));
    }

    public static TimeZone local() {
        const int index = __system_zone_index();
        if index >= 0 and index < __zone_count() { return TimeZone(index); }
        const String fallback_id = "Etc/UTC";
        const int fallback = __find_zone(fallback_id);
        if fallback >= 0 { return TimeZone(fallback); }
        return TimeZone(0);
    }

    public String id() const {
        if index < 0 { return String(); }
        const ZoneInfo info = __zone_info(index);
        return __pool_string(info.name_offset, info.name_length);
    }

    public UtcOffset offset_at(Timestamp t) const {
        if index < 0 { throw InvalidOperationException(); }
        const ZoneState state = __zone_state(index, t);
        return UtcOffset.from_seconds(state.offset);
    }

    public bool is_dst_at(Timestamp t) const {
        if index < 0 { throw InvalidOperationException(); }
        return __zone_state(index, t).dst;
    }

    public static bool operator==(const ref TimeZone a, const ref TimeZone b) {
        return a.index == b.index;
    }

    public static bool operator!=(const ref TimeZone a, const ref TimeZone b) {
        return a.index != b.index;
    }
}

// ---------------------------------------------------------------------------
// System local-zone resolution (platform-specific, evaluated per call).

#if target_os == TargetOS.Windows {
    private struct SystemTime {
        ushort wYear;
        ushort wMonth;
        ushort wDayOfWeek;
        ushort wDay;
        ushort wHour;
        ushort wMinute;
        ushort wSecond;
        ushort wMilliseconds;
    }

    // x64 DYNAMIC_TIME_ZONE_INFORMATION (timezoneapi.h): 432 bytes.
    private align(4) struct DynamicTimeZoneInformation {
        int Bias;
        ushort[32] StandardName;
        SystemTime StandardDate;
        int StandardBias;
        ushort[32] DaylightName;
        SystemTime DaylightDate;
        int DaylightBias;
        ushort[128] TimeZoneKeyName;
        byte DynamicDaylightTimeDisabled;
        byte[3] _reserved;
    }

    private extern uint GetDynamicTimeZoneInformation(DynamicTimeZoneInformation* info);

    private String __windows_key(const ref DynamicTimeZoneInformation info) {
        isize count = 0;
        while count < 128 and info.TimeZoneKeyName[count] != 0 { count += 1; }
        if count == 0 { return String(); }
        byte[] bytes = new byte[count];
        for i in 0..count {
            const int code_unit = info.TimeZoneKeyName[i] as int;
            if code_unit > 127 { return String(); }
            bytes[i] = code_unit as byte;
        }
        const Result<String, Utf8Error> parsed = String.from_bytes(bytes);
        if parsed.is_err() { return String(); }
        return parsed.unwrap();
    }

    private int __find_windows_key(const ref String key) {
        isize lo = 0;
        isize hi = __windows_count() as isize;
        while lo < hi {
            const isize mid = (lo + hi) / 2;
            const isize record = __windows_record(mid as int);
            const int name_offset = tz_u32(record);
            const int name_length = tz_u16(record + 4);
            const int order = __compare_table_name(key, name_offset, name_length);
            if order == 0 {
                const int zone_index = tz_u32(record + 8);
                if zone_index >= 0 and zone_index < __zone_count() {
                    return zone_index;
                }
                return -1;
            }
            if order < 0 { hi = mid; } else { lo = mid + 1; }
        }
        return -1;
    }

    private int __system_zone_index() {
        DynamicTimeZoneInformation info = DynamicTimeZoneInformation();
        // SAFETY: the API writes one fixed-size structure into the live ABI-layout local.
        unsafe { GetDynamicTimeZoneInformation(&info); }
        const String key = __windows_key(info);
        if key.is_empty() { return -1; }
        return __find_windows_key(key);
    }
}
#elif target_os == TargetOS.Linux or target_os == TargetOS.MacOS {
    private extern char* getenv(const char* name);
    private extern isize readlink(const char* path, char* buffer, usize size);
    private extern char* realpath(const char* path, char* resolved_path);

    private String __cstr(const char* p) {
        if p == null { return String(); }
        isize count = 0;
        // SAFETY: `p` is a NUL-terminated C string (getenv / fgets result).
        unsafe {
            while p[count] != 0 { count += 1; }
            if count == 0 { return String(); }
            byte[] bytes = new byte[count];
            for i in 0..count {
                bytes[i] = p[i] as byte;
            }
            const Result<String, Utf8Error> parsed = String.from_bytes(bytes);
            if parsed.is_err() { return String(); }
            return parsed.unwrap();
        }
    }

    private bool __zoneinfo_at(const ref String text, isize at) {
        const String needle = "zoneinfo/";
        if at < 0 or at + needle.length() > text.length() { return false; }
        for i in 0..needle.length() {
            if text[at + i] != needle[i] { return false; }
        }
        return true;
    }

    // Extracts the segment after the last "zoneinfo/" in a zone path.
    private String __extract_zone_id(const ref String path) {
        isize found = -1;
        isize at = 0;
        const isize limit = path.length() - 9;
        while at <= limit {
            if __zoneinfo_at(path, at) { found = at; }
            at += 1;
        }
        if found < 0 { return String(); }
        isize start = found + 9;
        while start < path.length() and (path[start] as int) == 47 { start += 1; }
        if start >= path.length() { return String(); }
        return path.substr(start, path.length() - start);
    }

    private int __zone_from_env() {
        const char* raw = null;
        // SAFETY: getenv returns either null or a NUL-terminated string owned by the C runtime.
        unsafe { raw = getenv(c"TZ"); }
        if raw == null { return -1; }
        String value = __cstr(raw);
        // POSIX: an empty TZ selects UTC; an unset TZ falls through to /etc/localtime.
        if value.is_empty() {
            const String utc_id = "Etc/UTC";
            return __find_zone(utc_id);
        }
        if (value[0] as int) == 58 {
            value = value.substr(1, value.length() - 1);
        }
        if value.is_empty() { return -1; }
        int index = __find_zone(value);
        if index >= 0 { return index; }
        const String extracted = __extract_zone_id(value);
        if not extracted.is_empty() {
            int found = __find_zone(extracted);
            if found >= 0 { return found; }
        }
        char[4096] resolved = [];
        char* real = null;
        // SAFETY: realpath writes a NUL-terminated path of at most PATH_MAX bytes into the buffer, or null.
        unsafe { real = realpath(value.cstr(), &resolved[0]); }
        if real == null { return -1; }
        const String canonical = __cstr(real);
        const String from_real = __extract_zone_id(canonical);
        if from_real.is_empty() { return -1; }
        return __find_zone(from_real);
    }

    private int __zone_from_localtime() {
        char[4096] buffer = [];
        isize count = 0;
        // SAFETY: readlink writes at most `sizeof(buffer)` bytes into the local array.
        unsafe { count = readlink(c"/etc/localtime", &buffer[0], 4096); }
        if count <= 0 { return -1; }
        byte[] bytes = new byte[count];
        for i in 0..count {
            bytes[i] = buffer[i] as byte;
        }
        const Result<String, Utf8Error> parsed = String.from_bytes(bytes);
        if parsed.is_err() { return -1; }
        const String target = parsed.unwrap();
        const String id = __extract_zone_id(target);
        if id.is_empty() { return -1; }
        return __find_zone(id);
    }

    private int __zone_from_timezone_file() {
        FILE* file = null;
        // SAFETY: fopen returns a live stream (checked below) or null; the path and mode are literals.
        unsafe { file = fopen(c"/etc/timezone", c"r"); }
        if file == null { return -1; }
        char[512] buffer = [];
        bool ok = false;
        // SAFETY: fgets writes at most 511 bytes plus NUL into the local buffer.
        unsafe { ok = fgets(&buffer[0], 512, file) != null; }
        // SAFETY: `file` was returned by fopen and is closed exactly once here.
        unsafe { fclose(file); }
        if not ok { return -1; }
        String id = __cstr(&buffer[0]).trim();
        if id.is_empty() { return -1; }
        return __find_zone(id);
    }

    private int __system_zone_index() {
        int index = __zone_from_env();
        if index >= 0 { return index; }
        index = __zone_from_localtime();
        if index >= 0 { return index; }
        return __zone_from_timezone_file();
    }
}
#else {
    private int __system_zone_index() {
        return -1;
    }
}

// ---------------------------------------------------------------------------
// Conversion extension methods.

public extend Timestamp {
    DateTime to_datetime_in(TimeZone zone) const {
        Timestamp self = Timestamp();
        // SAFETY: the receiver is a live Timestamp value for the duration of the call.
        unsafe { self = *this; }
        const UtcOffset offset = zone.offset_at(self);
        return self.to_datetime(offset);
    }

    DateTime to_local_datetime() const {
        return this.to_datetime_in(TimeZone.local());
    }
}

public extend DateTime {
    Result<Timestamp, LocalDatetimeError> to_timestamp_in(TimeZone zone) const {
        const String zone_id = zone.id();
        const int zone_index = __find_zone(zone_id);
        if zone_index < 0 { throw InvalidOperationException(); }
        const ZoneInfo info = __zone_info(zone_index);
        const OffsetList offsets = __candidate_offsets(info);
        const long local_micros = this.epoch_microseconds();
        long[] found = new long[offsets.count];
        isize count = 0;
        for i in 0..offsets.count {
            const int offset = offsets.values[i];
            const Option<Timestamp> candidate = __candidate_timestamp(local_micros, offset);
            if candidate.is_none() { continue; }
            const Timestamp instant = candidate.unwrap();
            if zone.offset_at(instant).seconds() != offset { continue; }
            bool duplicate = false;
            for j in 0..count {
                if found[j] == instant.unix_microseconds() {
                    duplicate = true;
                    break;
                }
            }
            if not duplicate {
                found[count] = instant.unix_microseconds();
                count += 1;
            }
        }
        if count == 0 {
            return Err(LocalDatetimeError.Nonexistent);
        }
        // Insertion sort by instant; at most a couple of candidates normally.
        for i in 1..count {
            const long value = found[i];
            isize j = i;
            while j > 0 and found[j - 1] > value {
                found[j] = found[j - 1];
                j -= 1;
            }
            found[j] = value;
        }
        if count == 1 {
            return Ok(Timestamp.from_unix_microseconds(found[0]));
        }
        return Err(LocalDatetimeError.Ambiguous(
            Timestamp.from_unix_microseconds(found[0]),
            Timestamp.from_unix_microseconds(found[count - 1])));
    }
}

// Civil DateTime (no timezone) -> absolute Timestamp using the system default
// timezone. Free function because Mulan extensions cannot add static methods,
// and `DateTime.to_timestamp` is already the fixed-offset method in std.datetime.
public Result<Timestamp, LocalDatetimeError> from_local_datetime(DateTime dt) {
    return dt.to_timestamp_in(TimeZone.local());
}
