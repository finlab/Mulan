unit std_datetime_pattern;

use cstd.stdio;
use std.datetime;

enum ErrKind {
    Syntax,
    Range,
}

bool match_parse_error(DateTimeParseError e, ErrKind kind, isize offset) {
    return match e {
        DateTimeParseError.Syntax(pos): kind == ErrKind.Syntax and pos == offset;
        DateTimeParseError.Range(pos): kind == ErrKind.Range and pos == offset;
    };
}

bool date_perr(String text, String pattern, ErrKind kind, isize offset) {
    Result<Date, DateTimeParseError> r = Date.parse(text, pattern);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

bool time_perr(String text, String pattern, ErrKind kind, isize offset) {
    Result<Time, DateTimeParseError> r = Time.parse(text, pattern);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

bool dt_perr(String text, String pattern, ErrKind kind, isize offset) {
    Result<DateTime, DateTimeParseError> r = DateTime.parse(text, pattern);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

bool ts_perr(String text, String pattern, ErrKind kind, isize offset) {
    Result<Timestamp, DateTimeParseError> r = Timestamp.parse(text, pattern);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

bool nano_perr(String text, String pattern, ErrKind kind, isize offset) {
    Result<NanoTimestamp, DateTimeParseError> r = NanoTimestamp.parse(text, pattern);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

bool date_pattern_throws(String text, String pattern) {
    bool threw = false;
    // SAFETY: deliberate invalid-pattern probe.
    unsafe {
        try {
            Result<Date, DateTimeParseError> r = Date.parse(text, pattern);
            if r.is_ok() { return false; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    return threw;
}

bool time_pattern_throws(String text, String pattern) {
    bool threw = false;
    // SAFETY: deliberate invalid-pattern probe.
    unsafe {
        try {
            Result<Time, DateTimeParseError> r = Time.parse(text, pattern);
            if r.is_ok() { return false; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    return threw;
}

bool dt_pattern_throws(String text, String pattern) {
    bool threw = false;
    // SAFETY: deliberate invalid-pattern probe.
    unsafe {
        try {
            Result<DateTime, DateTimeParseError> r = DateTime.parse(text, pattern);
            if r.is_ok() { return false; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    return threw;
}

bool ts_pattern_throws(String text, String pattern) {
    bool threw = false;
    // SAFETY: deliberate invalid-pattern probe.
    unsafe {
        try {
            Result<Timestamp, DateTimeParseError> r = Timestamp.parse(text, pattern);
            if r.is_ok() { return false; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    return threw;
}

bool date_format_throws(Date d, String pattern) {
    bool threw = false;
    // SAFETY: deliberate invalid-pattern formatting probe.
    unsafe {
        try {
            String s = d.to_string(pattern);
            if s.length() < 0 { return false; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    return threw;
}

bool time_format_throws(Time t, String pattern) {
    bool threw = false;
    // SAFETY: deliberate invalid-pattern formatting probe.
    unsafe {
        try {
            String s = t.to_string(pattern);
            if s.length() < 0 { return false; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    return threw;
}

bool ts_offset_format_throws(Timestamp ts, String pattern, UtcOffset offset) {
    bool threw = false;
    // SAFETY: deliberate sub-minute offset formatting probe.
    unsafe {
        try {
            String s = ts.to_string(pattern, offset);
            if s.length() < 0 { return false; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    return threw;
}

int main() {
    // --- Date format (lenient patterns) ---
    const Date d = Date.from_ymd(2026, 12, 22);
    if d.to_string("yyyy-MM-dd") != "2026-12-22" { return 1; }
    if Date.from_ymd(2026, 3, 5).to_string("yyyy-MM-dd") != "2026-03-05" { return 2; }
    if Date.from_ymd(2026, 3, 5).to_string("yyyy-M-d") != "2026-3-5" { return 3; }
    if Date.from_ymd(2026, 12, 22).to_string("yyyy-DDD") != "2026-356" { return 4; }
    if Date.from_ymd(2024, 12, 31).to_string("yyyy-DDD") != "2024-366" { return 5; }
    if Date.from_ymd(2024, 1, 5).to_string("yyyy-D") != "2024-5" { return 6; }
    if Date.from_ymd(2024, 1, 5).to_string("yyyy-DD") != "2024-05" { return 7; }
    if Date.from_ymd(2024, 1, 5).to_string("yyyy-DDD") != "2024-005" { return 8; }
    if Date.from_ymd(-1, 12, 31).to_string("yyyy-MM-dd") != "-0001-12-31" { return 9; }
    if Date.from_ymd(10000, 1, 1).to_string("yyyy-MM-dd") != "+10000-01-01" { return 10; }
    if Date.from_ymd(0, 2, 29).to_string("yyyy-MM-dd") != "0000-02-29" { return 11; }
    if d.to_string("yyyy'年'MM'月'dd'日'") != "2026年12月22日" { return 12; }
    if d.to_string("yyyy''MM") != "2026'12" { return 13; }
    if d.to_string("''") != "'" { return 14; }
    if d.to_string("'o''clock'") != "o'clock" { return 15; }
    if d.to_string("") != "" { return 16; }
    // lenient formatting accepts incomplete, repeated, adjacent, mixed patterns
    if d.to_string("yyyy") != "2026" { return 17; }
    if d.to_string("yyyy-MM-dd-yyyy") != "2026-12-22-2026" { return 18; }
    if d.to_string("yyyyMd") != "20261222" { return 19; }
    if d.to_string("yyyy-DDD-MM-dd") != "2026-356-12-22" { return 20; }
    if d.to_string("yyyyMMdd") != "20261222" { return 21; }

    // --- Time format ---
    const Time t = Time.from_hms(8, 4, 5, 123456);
    if t.to_string("HH:mm:ss.SSSSSS") != "08:04:05.123456" { return 30; }
    if t.to_string("H:m:s.SSS") != "8:4:5.123" { return 31; }
    if t.to_string("HH:mm:ss") != "08:04:05" { return 32; }
    if t.to_string("HH:mm:ss.S") != "08:04:05.1" { return 33; }
    if t.to_string("HH:mm:ss.SSS") != "08:04:05.123" { return 34; }
    if t.to_string("HHmmss") != "080405" { return 35; }
    if Time.from_hms(8, 4, 5).to_string("HH:mm:ss.SSS") != "08:04:05.000" { return 36; }
    if t.to_string("H") != "8" { return 37; }

    // --- DateTime format ---
    const DateTime dt = DateTime.from_ymd_hms(2026, 12, 22, 8, 4, 5, 123456);
    if dt.to_string("yyyy-MM-dd'T'HH:mm:ss.SSS") != "2026-12-22T08:04:05.123" { return 40; }
    if dt.to_string("yyyy-MM-dd'T'HH:mm:ss.SSSSSS") != "2026-12-22T08:04:05.123456" { return 41; }
    if dt.to_string("yyyy-MM-dd HH:mm:ss") != "2026-12-22 08:04:05" { return 42; }
    if dt.to_string("yyyyMMddHHmmss") != "20261222080405" { return 43; }
    if DateTime().to_string("yyyy-MM-dd'T'HH:mm:ss") != "1970-01-01T00:00:00" { return 44; }

    // --- Timestamp format ---
    const Timestamp epoch = Timestamp.from_unix_seconds(0);
    if epoch.to_string("yyyy-MM-dd HH:mm:ss XXX") != "1970-01-01 00:00:00 Z" { return 50; }
    if epoch.to_string("yyyy-MM-dd HH:mm:ss XXX", UtcOffset.from_seconds(28800)) != "1970-01-01 08:00:00 +08:00" { return 51; }
    if epoch.to_string("yyyy-MM-dd HH:mm:ss XXX", UtcOffset.from_seconds(-3600)) != "1969-12-31 23:00:00 -01:00" { return 52; }
    if epoch.to_string("yyyy-MM-dd HH:mm:ss XXX", UtcOffset.utc()) != "1970-01-01 00:00:00 Z" { return 53; }
    if epoch.to_string("yyyy-MM-dd HH:mm:ss", UtcOffset.from_seconds(1)) != "1970-01-01 00:00:01" { return 54; }
    if Timestamp.from_unix_seconds(3600).to_string("yyyy-MM-dd HH:mm:ss") != "1970-01-01 01:00:00" { return 55; }
    if epoch.to_string("yyyy-DDD") != "1970-001" { return 56; }
    if epoch.to_string("HH:mm") != "00:00" { return 57; }
    if not ts_offset_format_throws(epoch, "HH:mm:ssXXX", UtcOffset.from_seconds(1)) { return 58; }

    // --- NanoTimestamp format ---
    const NanoTimestamp nano = NanoTimestamp.from_unix_nanoseconds(123456789);
    if nano.to_string("yyyy-MM-dd'T'HH:mm:ss.SSSSSSSSSXXX") != "1970-01-01T00:00:00.123456789Z" { return 60; }
    if nano.to_string("HH:mm:ss.SSS") != "00:00:00.123" { return 61; }
    if nano.to_string("HH:mm:ss.SSSSSS") != "00:00:00.123456" { return 62; }
    if NanoTimestamp().to_string("yyyy-MM-dd HH:mm:ss.SSSSSSSSSXXX") != "1970-01-01 00:00:00.000000000Z" { return 63; }

    // --- Date parse ---
    Result<Date, DateTimeParseError> rd = Date.parse("2026-12-22", "yyyy-MM-dd");
    if rd.is_err() or rd.unwrap() != d { return 70; }
    Result<Date, DateTimeParseError> rd2 = Date.parse("2026-3-5", "yyyy-M-d");
    if rd2.is_err() or rd2.unwrap() != Date.from_ymd(2026, 3, 5) { return 71; }
    Result<Date, DateTimeParseError> rd3 = Date.parse("2026-03-05", "yyyy-M-d");
    if rd3.is_err() or rd3.unwrap() != Date.from_ymd(2026, 3, 5) { return 72; }
    Result<Date, DateTimeParseError> rd4 = Date.parse("2026/03/05", "yyyy/MM/dd");
    if rd4.is_err() or rd4.unwrap() != Date.from_ymd(2026, 3, 5) { return 73; }
    Result<Date, DateTimeParseError> rd5 = Date.parse("2026-356", "yyyy-DDD");
    if rd5.is_err() or rd5.unwrap() != d { return 74; }
    Result<Date, DateTimeParseError> rd6 = Date.parse("2024-366", "yyyy-DDD");
    if rd6.is_err() or rd6.unwrap() != Date.from_ymd(2024, 12, 31) { return 75; }
    Result<Date, DateTimeParseError> rd7 = Date.parse("2026年12月22日", "yyyy'年'MM'月'dd'日'");
    if rd7.is_err() or rd7.unwrap() != d { return 76; }
    Result<Date, DateTimeParseError> rd8 = Date.parse("2026'12'22", "yyyy''MM''dd");
    if rd8.is_err() or rd8.unwrap() != d { return 77; }
    Result<Date, DateTimeParseError> rd9 = Date.parse("+10000-01-01", "yyyy-MM-dd");
    if rd9.is_err() or rd9.unwrap() != Date.from_ymd(10000, 1, 1) { return 78; }
    Result<Date, DateTimeParseError> rd10 = Date.parse("-0001-12-31", "yyyy-MM-dd");
    if rd10.is_err() or rd10.unwrap() != Date.from_ymd(-1, 12, 31) { return 79; }
    Result<Date, DateTimeParseError> rd11 = Date.parse("20261222", "yyyyMMdd");
    if rd11.is_err() or rd11.unwrap() != d { return 80; }
    Result<Date, DateTimeParseError> rd12 = Date.parse("22-12-2026", "dd-MM-yyyy");
    if rd12.is_err() or rd12.unwrap() != d { return 81; }

    // --- Time parse ---
    Result<Time, DateTimeParseError> rt = Time.parse("08:04:05.123456", "HH:mm:ss.SSSSSS");
    if rt.is_err() or rt.unwrap() != t { return 85; }
    Result<Time, DateTimeParseError> rt2 = Time.parse("8:4:5", "H:m:s");
    if rt2.is_err() or rt2.unwrap() != Time.from_hms(8, 4, 5) { return 86; }
    Result<Time, DateTimeParseError> rt3 = Time.parse("08:04:05.123", "HH:mm:ss.SSS");
    if rt3.is_err() or rt3.unwrap() != Time.from_hms(8, 4, 5, 123000) { return 87; }
    Result<Time, DateTimeParseError> rt4 = Time.parse("080405", "HHmmss");
    if rt4.is_err() or rt4.unwrap() != Time.from_hms(8, 4, 5) { return 88; }
    Result<Time, DateTimeParseError> rt5 = Time.parse("08:04:05.5", "HH:mm:ss.S");
    if rt5.is_err() or rt5.unwrap() != Time.from_hms(8, 4, 5, 500000) { return 89; }

    // --- DateTime parse ---
    Result<DateTime, DateTimeParseError> rdt = DateTime.parse("2026-12-22T08:04:05.123", "yyyy-MM-dd'T'HH:mm:ss.SSS");
    if rdt.is_err() or rdt.unwrap() != DateTime.from_ymd_hms(2026, 12, 22, 8, 4, 5, 123000) { return 92; }
    Result<DateTime, DateTimeParseError> rdt2 = DateTime.parse("20261222080405", "yyyyMMddHHmmss");
    if rdt2.is_err() or rdt2.unwrap() != DateTime.from_ymd_hms(2026, 12, 22, 8, 4, 5) { return 93; }
    Result<DateTime, DateTimeParseError> rdt3 = DateTime.parse("2026-12-22 08:04:05", "yyyy-MM-dd HH:mm:ss");
    if rdt3.is_err() or rdt3.unwrap() != DateTime.from_ymd_hms(2026, 12, 22, 8, 4, 5) { return 94; }

    // --- Timestamp parse ---
    Result<Timestamp, DateTimeParseError> rts = Timestamp.parse("2026-12-22 08:00:00", "yyyy-MM-dd HH:mm:ss");
    if rts.is_err() { return 100; }
    if rts.unwrap() != DateTime.from_ymd_hms(2026, 12, 22, 8, 0, 0).to_utc_timestamp() { return 1000; }
    Result<Timestamp, DateTimeParseError> rts2 = Timestamp.parse("2026-12-22 08:00:00+08:00", "yyyy-MM-dd HH:mm:ssXXX");
    if rts2.is_err() { return 101; }
    if rts2.unwrap() != DateTime.from_ymd_hms(2026, 12, 22, 0, 0, 0).to_utc_timestamp() { return 1001; }
    Result<Timestamp, DateTimeParseError> rts3 = Timestamp.parse("1970-01-01 00:00:00", "yyyy-MM-dd HH:mm:ss");
    if rts3.is_err() or rts3.unwrap() != Timestamp() { return 102; }
    Result<Timestamp, DateTimeParseError> rts4 = Timestamp.parse("1969-12-31 23:00:00-01:00", "yyyy-MM-dd HH:mm:ssXXX");
    if rts4.is_err() or rts4.unwrap() != Timestamp() { return 103; }
    Result<Timestamp, DateTimeParseError> rts5 = Timestamp.parse("1970-01-01T00:00:00Z", "yyyy-MM-dd'T'HH:mm:ssXXX");
    if rts5.is_err() or rts5.unwrap() != Timestamp() { return 104; }
    Result<Timestamp, DateTimeParseError> rts6 = Timestamp.parse("1970-01-01 00:00:00.123456", "yyyy-MM-dd HH:mm:ss.SSSSSS");
    if rts6.is_err() or rts6.unwrap().unix_microseconds() != 123456 { return 105; }
    Result<Timestamp, DateTimeParseError> rts7 = Timestamp.parse("2026-12-22 08:00:00+05:30", "yyyy-MM-dd HH:mm:ssXXX");
    if rts7.is_err() { return 106; }
    if rts7.unwrap() != DateTime.from_ymd_hms(2026, 12, 22, 2, 30, 0).to_utc_timestamp() { return 107; }

    // --- NanoTimestamp parse ---
    Result<NanoTimestamp, DateTimeParseError> rn = NanoTimestamp.parse("1970-01-01 00:00:00.000000001", "yyyy-MM-dd HH:mm:ss.SSSSSSSSS");
    if rn.is_err() or rn.unwrap().unix_nanoseconds() != 1 { return 110; }
    Result<NanoTimestamp, DateTimeParseError> rn2 = NanoTimestamp.parse("1970-01-01 00:00:00.5", "yyyy-MM-dd HH:mm:ss.S");
    if rn2.is_err() or rn2.unwrap().unix_nanoseconds() != 500000000 { return 111; }
    Result<NanoTimestamp, DateTimeParseError> rn3 = NanoTimestamp.parse("1970-01-01 08:00:00.000000001+08:00", "yyyy-MM-dd HH:mm:ss.SSSSSSSSSXXX");
    if rn3.is_err() or rn3.unwrap().unix_nanoseconds() != 1 { return 112; }

    // --- parse errors ---
    const ErrKind SYN = ErrKind.Syntax;
    const ErrKind RNG = ErrKind.Range;
    if not date_perr("2026-02-30", "yyyy-MM-dd", RNG, 8) { return 120; }
    if not date_perr("2023-02-29", "yyyy-MM-dd", RNG, 8) { return 121; }
    if not date_perr("2026-13-01", "yyyy-MM-dd", RNG, 5) { return 122; }
    if not date_perr("2026-00-01", "yyyy-MM-dd", RNG, 5) { return 123; }
    if not date_perr("2026-04-31", "yyyy-MM-dd", RNG, 8) { return 124; }
    if not date_perr("2023-366", "yyyy-DDD", RNG, 5) { return 125; }
    if not date_perr("2026-1-5", "yyyy-MM-dd", SYN, 6) { return 126; }
    if not date_perr("2026-12-22x", "yyyy-MM-dd", SYN, 10) { return 127; }
    if not date_perr("x026-12-22", "yyyy-MM-dd", SYN, 0) { return 128; }
    if not date_perr("2026-12-22", "yyyy/MM/dd", SYN, 4) { return 129; }
    if not date_perr("22-13-2026", "dd-MM-yyyy", RNG, 3) { return 138; }
    if not time_perr("24:00:00", "HH:mm:ss", RNG, 0) { return 130; }
    if not time_perr("08:60:00", "HH:mm:ss", RNG, 3) { return 131; }
    if not time_perr("08:04:60", "HH:mm:ss", RNG, 6) { return 132; }
    if not dt_perr("2026-02-29T00:00:00", "yyyy-MM-dd'T'HH:mm:ss", RNG, 8) { return 133; }
    if not dt_perr("2026-12-22T24:00:00", "yyyy-MM-dd'T'HH:mm:ss", RNG, 11) { return 134; }
    if not ts_perr("1970-01-01T00:00:00+19:00", "yyyy-MM-dd'T'HH:mm:ssXXX", RNG, 19) { return 135; }
    if not ts_perr("1970-01-01T00:00:00", "yyyy-MM-dd HH:mm:ss", SYN, 10) { return 136; }
    if not nano_perr("1970-01-01 00:00:00.1234567890", "yyyy-MM-dd HH:mm:ss.SSSSSSSSS", SYN, 29) { return 137; }

    // --- strict pattern rejection (DateTimeException) ---
    if not date_pattern_throws("2026", "yyyy") { return 140; }
    if not date_pattern_throws("2026-12", "yyyy-MM") { return 141; }
    if not date_pattern_throws("12-22", "MM-dd") { return 142; }
    if not time_pattern_throws("08:04", "HH:mm") { return 143; }
    if not dt_pattern_throws("2026-12-22", "yyyy-MM-dd") { return 144; }
    if not dt_pattern_throws("08:04:05", "HH:mm:ss") { return 145; }
    if not ts_pattern_throws("2026-12-22 08:00:00", "yyyy-MM-dd HH:mm") { return 146; }
    if not date_pattern_throws("20261222", "yyyyMd") { return 147; }
    if not time_pattern_throws("080405", "Hmmss") { return 148; }
    if not date_pattern_throws("2026-356-12-22", "yyyy-DDD-MM-dd") { return 149; }
    if not date_pattern_throws("2026-12-22-2026", "yyyy-MM-dd-yyyy") { return 150; }
    if not date_pattern_throws("2026-12-22-12", "yyyy-MM-dd-MM") { return 151; }
    if not date_pattern_throws("2026-12-22", "yyyy-QQ") { return 152; }
    if not date_pattern_throws("26-12-22", "yy-MM-dd") { return 153; }
    if not date_pattern_throws("2026-12-22", "yyyyy-MM-dd") { return 154; }
    if not date_pattern_throws("2026-12-22T", "yyyy-MM-ddT") { return 155; }
    if not date_pattern_throws("2026-12-22", "yyyy'") { return 156; }
    if not time_pattern_throws("2026-12-22", "yyyy-MM-dd") { return 157; }
    if not dt_pattern_throws("2026-12-22 08:04:05+00:00", "yyyy-MM-dd HH:mm:ssXXX") { return 158; }
    if not date_format_throws(d, "HH") { return 159; }
    if not date_format_throws(d, "yy") { return 160; }
    if not date_format_throws(d, "yyyy'") { return 161; }
    if not date_format_throws(d, "yyyy-MM-ddT") { return 162; }
    if not date_format_throws(d, "MMM") { return 163; }
    if not time_format_throws(t, "HH:mm:ss.SSSSSSS") { return 164; }

    // SAFETY: the test driver writes to stdout through C stdio.
    unsafe {
        puts(c"pattern format ok");
        puts(c"pattern parse ok");
        puts(c"pattern errors ok");
        puts(c"pattern strict ok");
        puts(c"std datetime pattern ok");
    }
    return 0;
}
