unit std_datetime_pattern_edge;

use cstd.stdio;
use std.datetime;
use std.string;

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

bool date_err(String text, String pattern, ErrKind kind, isize offset) {
    Result<Date, DateTimeParseError> r = Date.parse(text, pattern);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

bool time_err(String text, String pattern, ErrKind kind, isize offset) {
    Result<Time, DateTimeParseError> r = Time.parse(text, pattern);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

bool dt_err(String text, String pattern, ErrKind kind, isize offset) {
    Result<DateTime, DateTimeParseError> r = DateTime.parse(text, pattern);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

bool ts_err(String text, String pattern, ErrKind kind, isize offset) {
    Result<Timestamp, DateTimeParseError> r = Timestamp.parse(text, pattern);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

bool nano_err(String text, String pattern, ErrKind kind, isize offset) {
    Result<NanoTimestamp, DateTimeParseError> r = NanoTimestamp.parse(text, pattern);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

bool date_pthrows(String text, String pattern) {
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

bool time_pthrows(String text, String pattern) {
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

bool dt_pthrows(String text, String pattern) {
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

bool ts_pthrows(String text, String pattern) {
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

bool nano_pthrows(String text, String pattern) {
    bool threw = false;
    // SAFETY: deliberate invalid-pattern probe.
    unsafe {
        try {
            Result<NanoTimestamp, DateTimeParseError> r = NanoTimestamp.parse(text, pattern);
            if r.is_ok() { return false; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    return threw;
}

bool date_fthrows(Date d, String pattern) {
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

bool time_fthrows(Time t, String pattern) {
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

bool ts_fthrows(Timestamp ts, String pattern) {
    bool threw = false;
    // SAFETY: deliberate invalid-pattern formatting probe.
    unsafe {
        try {
            String s = ts.to_string(pattern);
            if s.length() < 0 { return false; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    return threw;
}

bool nano_fthrows(NanoTimestamp ns, String pattern) {
    bool threw = false;
    // SAFETY: deliberate invalid-pattern formatting probe.
    unsafe {
        try {
            String s = ns.to_string(pattern);
            if s.length() < 0 { return false; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    return threw;
}

bool dt_fthrows(DateTime dt, String pattern) {
    bool threw = false;
    // SAFETY: deliberate invalid-pattern formatting probe.
    unsafe {
        try {
            String s = dt.to_string(pattern);
            if s.length() < 0 { return false; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    return threw;
}

String pattern_repeat(char ch, int count) {
    StringBuilder sb = StringBuilder();
    int i = 0;
    while i < count {
        sb.append_char(ch);
        i += 1;
    }
    return sb.to_string();
}

bool check_format_token_matrix() {
    const Date d = Date.from_ymd(2026, 12, 22);
    const Time t = Time.from_hms(8, 4, 5, 123456);
    const DateTime dt = DateTime.from_ymd_hms(2026, 12, 22, 8, 4, 5, 123456);
    const Timestamp ts = Timestamp();
    const NanoTimestamp ns = NanoTimestamp();
    int ti = 0;
    while ti < 9 {
        int code = 121;
        if ti == 1 { code = 77; }
        else if ti == 2 { code = 100; }
        else if ti == 3 { code = 68; }
        else if ti == 4 { code = 72; }
        else if ti == 5 { code = 109; }
        else if ti == 6 { code = 115; }
        else if ti == 7 { code = 83; }
        else if ti == 8 { code = 88; }
        int count = 1;
        while count <= 10 {
            String pat = pattern_repeat(code as char, count);
            const bool y_ok = code == 121 and count == 4;
            const bool md_ok = (code == 77 or code == 100) and count <= 2;
            const bool doy_ok = code == 68 and count <= 3;
            const bool hms_ok = (code == 72 or code == 109 or code == 115) and count <= 2;
            const bool frac_ok = code == 83 and count <= 6;
            const bool off_ok = code == 88 and count == 3;
            const bool date_dd_bad = code == 68 and count == 2;
            if (not date_fthrows(d, pat)) != ((y_ok or md_ok or doy_ok) and not date_dd_bad) {
                return false;
            }
            if (not time_fthrows(t, pat)) != (hms_ok or frac_ok) { return false; }
            if (not dt_fthrows(dt, pat))
                != ((y_ok or md_ok or doy_ok or hms_ok or frac_ok) and not date_dd_bad) {
                return false;
            }
            if (not ts_fthrows(ts, pat)) != (y_ok or md_ok or doy_ok or hms_ok or frac_ok or off_ok) {
                return false;
            }
            if (not nano_fthrows(ns, pat))
                != (y_ok or md_ok or doy_ok or hms_ok or (code == 83 and count <= 9) or off_ok) {
                return false;
            }
            count += 1;
        }
        ti += 1;
    }
    return true;
}

bool check_ascii_letter_rejection() {
    const Date d = Date.from_ymd(2026, 12, 22);
    const Time t = Time.from_hms(8, 4, 5, 123456);
    const DateTime dt = DateTime.from_ymd_hms(2026, 12, 22, 8, 4, 5, 123456);
    const Timestamp ts = Timestamp();
    const NanoTimestamp ns = NanoTimestamp();
    int code = 65;
    while code <= 122 {
        if code > 90 and code < 97 { code = 97; }
        String pat = pattern_repeat(code as char, 1);
        const bool date_allowed = code == 77 or code == 100 or code == 68;
        const bool time_allowed = code == 72 or code == 109 or code == 115 or code == 83;
        const bool dt_allowed = date_allowed or time_allowed;
        const bool ts_allowed = dt_allowed;
        if (not date_fthrows(d, pat)) != date_allowed { return false; }
        if (not time_fthrows(t, pat)) != time_allowed { return false; }
        if (not dt_fthrows(dt, pat)) != dt_allowed { return false; }
        if (not ts_fthrows(ts, pat)) != ts_allowed { return false; }
        if (not nano_fthrows(ns, pat)) != dt_allowed { return false; }
        code += 1;
    }
    return true;
}

bool ts_offset_overflow(Timestamp ts, int offset_seconds) {
    bool threw = false;
    // SAFETY: deliberate offset-conversion overflow probe.
    unsafe {
        try {
            String s = ts.to_string("yyyy-MM-dd HH:mm:ss", UtcOffset.from_seconds(offset_seconds));
            if s.length() < 0 { return false; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    return threw;
}

bool date_roundtrip_doy(long days) {
    Date d = Date.from_epoch_days(days);
    String text = d.to_string("yyyy-DDD");
    Result<Date, DateTimeParseError> r = Date.parse(text, "yyyy-DDD");
    if r.is_err() { return false; }
    return r.unwrap() == d;
}

bool ts_roundtrip(long micros) {
    Timestamp t = Timestamp.from_unix_microseconds(micros);
    String text = t.to_string("yyyy-MM-dd HH:mm:ss.SSSSSS");
    Result<Timestamp, DateTimeParseError> r = Timestamp.parse(text, "yyyy-MM-dd HH:mm:ss.SSSSSS");
    if r.is_err() { return false; }
    return r.unwrap() == t;
}

bool ts_roundtrip_doy(long micros) {
    Timestamp t = Timestamp.from_unix_microseconds(micros);
    String text = t.to_string("yyyy-DDD HH:mm:ss.SSSSSS");
    Result<Timestamp, DateTimeParseError> r = Timestamp.parse(text, "yyyy-DDD HH:mm:ss.SSSSSS");
    if r.is_err() { return false; }
    return r.unwrap() == t;
}

bool ts_roundtrip_compact(long micros) {
    Timestamp t = Timestamp.from_unix_microseconds(micros);
    String text = t.to_string("yyyyMMddHHmmssSSSSSS");
    Result<Timestamp, DateTimeParseError> r = Timestamp.parse(text, "yyyyMMddHHmmssSSSSSS");
    if r.is_err() { return false; }
    return r.unwrap() == t;
}

bool ts_roundtrip_offset(long micros, int offset_seconds) {
    Timestamp t = Timestamp.from_unix_microseconds(micros);
    UtcOffset off = UtcOffset.from_seconds(offset_seconds);
    String text = t.to_string("yyyy-MM-dd HH:mm:ss.SSSSSS XXX", off);
    Result<Timestamp, DateTimeParseError> r = Timestamp.parse(text, "yyyy-MM-dd HH:mm:ss.SSSSSS XXX");
    if r.is_err() { return false; }
    return r.unwrap() == t;
}

bool nano_roundtrip(long nanos) {
    NanoTimestamp n = NanoTimestamp.from_unix_nanoseconds(nanos);
    String text = n.to_string("yyyy-MM-dd HH:mm:ss.SSSSSSSSS");
    Result<NanoTimestamp, DateTimeParseError> r = NanoTimestamp.parse(text, "yyyy-MM-dd HH:mm:ss.SSSSSSSSS");
    if r.is_err() { return false; }
    return r.unwrap() == n;
}

bool nano_roundtrip_offset(long nanos, int offset_seconds) {
    NanoTimestamp n = NanoTimestamp.from_unix_nanoseconds(nanos);
    String off_text = "Z";
    if offset_seconds == 3600 { off_text = "+01:00"; }
    else if offset_seconds == -3600 { off_text = "-01:00"; }
    else if offset_seconds == 19800 { off_text = "+05:30"; }
    else if offset_seconds == -18000 { off_text = "-05:00"; }
    else if offset_seconds == 64800 { off_text = "+18:00"; }
    const long shift = (offset_seconds as long) * 1000000000;
    NanoTimestamp local = NanoTimestamp.from_unix_nanoseconds(nanos + shift);
    String text = local.to_string("yyyy-MM-dd HH:mm:ss.SSSSSSSSS") + " " + off_text;
    Result<NanoTimestamp, DateTimeParseError> r = NanoTimestamp.parse(text, "yyyy-MM-dd HH:mm:ss.SSSSSSSSS XXX");
    if r.is_err() { return false; }
    return r.unwrap() == n;
}

bool date_roundtrip(long days) {
    Date d = Date.from_epoch_days(days);
    String text = d.to_string("yyyy-MM-dd");
    Result<Date, DateTimeParseError> r = Date.parse(text, "yyyy-MM-dd");
    if r.is_err() { return false; }
    return r.unwrap() == d;
}

int main() {
    const ErrKind SYN = ErrKind.Syntax;
    const ErrKind RNG = ErrKind.Range;

    if not check_format_token_matrix() { return 390; }
    if not check_ascii_letter_rejection() { return 391; }

    // --- zero values ---
    if Date().to_string("yyyy-MM-dd") != "1970-01-01" { return 1; }
    if Time().to_string("HH:mm:ss.SSSSSS") != "00:00:00.000000" { return 2; }
    if DateTime().to_string("yyyy-MM-dd HH:mm:ss") != "1970-01-01 00:00:00" { return 3; }
    if Timestamp().to_string("yyyy-MM-dd HH:mm:ss.SSSSSS XXX") != "1970-01-01 00:00:00.000000 Z" { return 4; }
    if NanoTimestamp().to_string("yyyy-MM-dd HH:mm:ss.SSSSSSSSSXXX") != "1970-01-01 00:00:00.000000000Z" { return 5; }

    // --- formatting widths and padding ---
    const Date jan9 = Date.from_ymd(2026, 1, 9);
    if jan9.to_string("M") != "1" or jan9.to_string("MM") != "01" { return 10; }
    if jan9.to_string("d") != "9" or jan9.to_string("dd") != "09" { return 11; }
    const Date dec22 = Date.from_ymd(2026, 12, 22);
    if dec22.to_string("M") != "12" or dec22.to_string("MM") != "12" { return 12; }
    if dec22.to_string("d") != "22" or dec22.to_string("dd") != "22" { return 13; }
    const Date doy1 = Date.from_ymd(2026, 1, 1);
    if doy1.to_string("D") != "1" or doy1.to_string("DD") != "01" or doy1.to_string("DDD") != "001" { return 14; }
    const Date doy5 = Date.from_ymd(2026, 1, 5);
    if doy5.to_string("D") != "5" or doy5.to_string("DD") != "05" or doy5.to_string("DDD") != "005" { return 15; }
    const Date doy100 = Date.from_ymd(2026, 4, 10);
    if doy100.to_string("D") != "100" or doy100.to_string("DDD") != "100" { return 16; }
    const Date doy365 = Date.from_ymd(2026, 12, 31);
    if doy365.to_string("D") != "365" or doy365.to_string("DDD") != "365" { return 17; }
    const Date leapDoy366 = Date.from_ymd(2024, 12, 31);
    if leapDoy366.to_string("D") != "366" or leapDoy366.to_string("DDD") != "366" { return 18; }
    if Date.from_ymd(1, 2, 3).to_string("yyyy-MM-dd") != "0001-02-03" { return 19; }
    if Date.from_ymd(9999, 12, 31).to_string("yyyy-MM-dd") != "9999-12-31" { return 20; }
    if Date.from_ymd(10000, 1, 1).to_string("yyyy-MM-dd") != "+10000-01-01" { return 21; }
    if Date.from_ymd(-1, 1, 1).to_string("yyyy-MM-dd") != "-0001-01-01" { return 22; }
    if Date.from_ymd(-9999, 12, 31).to_string("yyyy-MM-dd") != "-9999-12-31" { return 23; }
    if Date.from_ymd(-10000, 1, 1).to_string("yyyy-MM-dd") != "-10000-01-01" { return 24; }
    if Date.from_ymd(123456, 7, 8).to_string("yyyy-MM-dd") != "+123456-07-08" { return 25; }
    if Date.from_ymd(-123456, 7, 8).to_string("yyyy-MM-dd") != "-123456-07-08" { return 26; }
    if Date.from_ymd(0, 2, 29).to_string("yyyy-MM-dd") != "0000-02-29" { return 27; }

    const Time t0 = Time.from_hms(0, 0, 0, 0);
    if t0.to_string("H:m:s") != "0:0:0" or t0.to_string("HH:mm:ss") != "00:00:00" { return 30; }
    if Time.from_hms(9, 5, 7, 100000).to_string("H:m:s.S") != "9:5:7.1" { return 31; }
    if Time.from_hms(9, 5, 7, 100000).to_string("SS") != "10" { return 32; }
    if Time.from_hms(9, 5, 7, 100000).to_string("SSSSSS") != "100000" { return 33; }
    if Time.from_hms(9, 5, 7, 999999).to_string("S") != "9" { return 34; }
    if Time.from_hms(9, 5, 7, 999999).to_string("SS") != "99" { return 35; }
    if Time.from_hms(9, 5, 7, 999999).to_string("SSS") != "999" { return 36; }
    if Time.from_hms(9, 5, 7, 999999).to_string("SSSSSS") != "999999" { return 37; }
    if Time.from_hms(9, 5, 7, 1).to_string("SSSSSS") != "000001" { return 38; }
    if Time.from_hms(23, 59, 59, 999999).to_string("HH:mm:ss.SSSSSS") != "23:59:59.999999" { return 39; }

    const NanoTimestamp nMaxFrac = NanoTimestamp.from_unix_nanoseconds(999999999);
    if nMaxFrac.to_string("SSSSSSSSS") != "999999999" { return 40; }
    if nMaxFrac.to_string("SSSSSSSS") != "99999999" { return 41; }
    if nMaxFrac.to_string("SSSSSSS") != "9999999" { return 42; }
    if nMaxFrac.to_string("SSSSSS") != "999999" { return 43; }
    if nMaxFrac.to_string("SSS") != "999" { return 44; }
    if NanoTimestamp.from_unix_nanoseconds(1).to_string("SSSSSSSSS") != "000000001" { return 45; }

    // --- negative instants ---
    if Timestamp.from_unix_microseconds(-1).to_string("yyyy-MM-dd HH:mm:ss.SSSSSS") != "1969-12-31 23:59:59.999999" { return 50; }
    if Timestamp.from_unix_microseconds(-1000000).to_string("yyyy-MM-dd HH:mm:ss.SSSSSS") != "1969-12-31 23:59:59.000000" { return 51; }
    if Timestamp.from_unix_seconds(-86400).to_string("yyyy-MM-dd HH:mm:ss XXX") != "1969-12-31 00:00:00 Z" { return 52; }
    if NanoTimestamp.from_unix_nanoseconds(-1).to_string("yyyy-MM-dd HH:mm:ss.SSSSSSSSS") != "1969-12-31 23:59:59.999999999" { return 53; }
    if DateTime.from_ymd_hms(1969, 12, 31, 23, 59, 59, 999999).to_string("yyyy-MM-dd HH:mm:ss.SSSSSS") != "1969-12-31 23:59:59.999999" { return 54; }
    Result<Timestamp, DateTimeParseError> neg1 = Timestamp.parse("1969-12-31 23:59:59.999999", "yyyy-MM-dd HH:mm:ss.SSSSSS");
    if neg1.is_err() or neg1.unwrap().unix_microseconds() != -1 { return 55; }
    Result<NanoTimestamp, DateTimeParseError> negn = NanoTimestamp.parse("1969-12-31 23:59:59.999999999", "yyyy-MM-dd HH:mm:ss.SSSSSSSSS");
    if negn.is_err() or negn.unwrap().unix_nanoseconds() != -1 { return 56; }

    // --- expanded and signed years parse ---
    if Date.parse("+0000-01-01", "yyyy-MM-dd").unwrap() != Date.from_ymd(0, 1, 1) { return 60; }
    if Date.parse("0000-02-29", "yyyy-MM-dd").unwrap() != Date.from_ymd(0, 2, 29) { return 61; }
    if Date.parse("+123456-07-08", "yyyy-MM-dd").unwrap() != Date.from_ymd(123456, 7, 8) { return 62; }
    if Date.parse("-123456-07-08", "yyyy-MM-dd").unwrap() != Date.from_ymd(-123456, 7, 8) { return 63; }
    if Date.parse("-00011231", "yyyyMMdd").unwrap() != Date.from_ymd(-1, 12, 31) { return 64; }
    if Date.parse("+00120102", "yyyyMMdd").unwrap() != Date.from_ymd(12, 1, 2) { return 65; }
    if Date.parse("+2026-01-01", "yyyy-MM-dd").unwrap() != Date.from_ymd(2026, 1, 1) { return 66; }

    // --- day-of-year boundaries ---
    if Date.parse("2024-060", "yyyy-DDD").unwrap() != Date.from_ymd(2024, 2, 29) { return 70; }
    if Date.parse("2023-060", "yyyy-DDD").unwrap() != Date.from_ymd(2023, 3, 1) { return 71; }
    if Date.parse("2024-001", "yyyy-DDD").unwrap() != Date.from_ymd(2024, 1, 1) { return 72; }
    if Date.parse("2024-366", "yyyy-DDD").unwrap() != Date.from_ymd(2024, 12, 31) { return 73; }
    if Date.parse("1900-060", "yyyy-DDD").unwrap() != Date.from_ymd(1900, 3, 1) { return 74; }
    if Date.parse("2000-060", "yyyy-DDD").unwrap() != Date.from_ymd(2000, 2, 29) { return 75; }
    if Date.parse("2024060", "yyyyDDD").unwrap() != Date.from_ymd(2024, 2, 29) { return 76; }
    if Date.parse("202460", "yyyyDD").unwrap() != Date.from_ymd(2024, 2, 29) { return 77; }
    if not date_err("2024-367", "yyyy-DDD", RNG, 5) { return 78; }
    if not date_err("2023-366", "yyyy-DDD", RNG, 5) { return 79; }
    if not date_err("2024-000", "yyyy-DDD", RNG, 5) { return 80; }

    // --- fixed-width adjacent tokens and token reordering ---
    if Time.parse("080405123", "HHmmssSSS").unwrap() != Time.from_hms(8, 4, 5, 123000) { return 85; }
    if Time.parse("08:04:051", "HH:mm:ssS").unwrap() != Time.from_hms(8, 4, 5, 100000) { return 86; }
    if Time.parse("080405", "HHmmss").unwrap() != Time.from_hms(8, 4, 5) { return 87; }
    if Time.parse("8:04:5", "H:mm:s").unwrap() != Time.from_hms(8, 4, 5) { return 88; }
    if Time.parse("08:4:05", "HH:m:ss").unwrap() != Time.from_hms(8, 4, 5) { return 89; }
    if Time.parse("08:04:05.1", "HH:mm:ss.S").unwrap() != Time.from_hms(8, 4, 5, 100000) { return 158; }
    if DateTime.parse("08:04:05 2026-12-22", "HH:mm:ss yyyy-MM-dd").unwrap() != DateTime.from_ymd_hms(2026, 12, 22, 8, 4, 5) { return 90; }
    if Timestamp.parse("+08:00 2026-12-22 08:00:00", "XXX yyyy-MM-dd HH:mm:ss").unwrap() != DateTime.from_ymd_hms(2026, 12, 22, 0, 0, 0).to_utc_timestamp() { return 91; }
    if Date.parse("22/12/2026", "dd/MM/yyyy").unwrap() != dec22 { return 92; }

    // --- quoting and literals ---
    if dec22.to_string("''''") != "''" { return 95; }
    if dec22.to_string("'a''b'") != "a'b" { return 96; }
    if dec22.to_string("'yyyy'") != "yyyy" { return 97; }
    if dec22.to_string("'2026'") != "2026" { return 98; }
    if dec22.to_string("'年''月'") != "年'月" { return 99; }
    if dec22.to_string("yyyy'年'") != "2026年" { return 100; }
    if dec22.to_string("年-月") != "年-月" { return 101; }
    if dec22.to_string("'-'") != "-" { return 102; }
    if dec22.to_string("yyyy'🎉'MM") != "2026🎉12" { return 107; }
    if Date.parse("2026🎉12-22", "yyyy'🎉'MM-dd").unwrap() != dec22 { return 108; }
    if Date.parse("x2026-12-22", "'x'yyyy-MM-dd").unwrap() != dec22 { return 103; }
    if Date.parse("2026年'月12-22", "yyyy'年''月'MM-dd").unwrap() != dec22 { return 104; }
    if Date.parse("2026-12-22", "yyyy'-'MM'-'dd").unwrap() != dec22 { return 105; }
    if Date.parse("2026'12-22", "yyyy''MM-dd").unwrap() != dec22 { return 106; }

    // --- lenient formatting specifics ---
    if dec22.to_string("yyyy/yyyy/MM/dd") != "2026/2026/12/22" { return 110; }
    if dec22.to_string("MM-M") != "12-12" { return 111; }
    if dec22.to_string("yyyyMd") != "20261222" { return 112; }
    if DateTime.from_ymd_hms(2026, 3, 5, 8, 4, 5).to_string("yyyyMdHms") != "202635845" { return 113; }
    if DateTime.from_ymd_hms(2026, 3, 5, 8, 4, 5).to_string("yyyyMMddHHmmssSSS") != "20260305080405000" { return 114; }
    if dec22.to_string("D-M-d") != "356-12-22" { return 115; }
    if dec22.to_string("'hello'") != "hello" { return 116; }
    if dec22.to_string("-/. ") != "-/. " { return 117; }
    if Time.from_hms(8, 4, 5, 123456).to_string("ss-s/SSS-S") != "05-5/123-1" { return 118; }

    // --- malformed formatting patterns (DateTimeException) ---
    if not date_fthrows(dec22, "yy") { return 120; }
    if not date_fthrows(dec22, "y") { return 121; }
    if not date_fthrows(dec22, "yyy") { return 122; }
    if not date_fthrows(dec22, "yyyyy") { return 123; }
    if not date_fthrows(dec22, "MMM") { return 124; }
    if not date_fthrows(dec22, "MMMM") { return 125; }
    if not date_fthrows(dec22, "ddd") { return 126; }
    if not date_fthrows(dec22, "DDDD") { return 127; }
    if not date_fthrows(dec22, "X") { return 128; }
    if not date_fthrows(dec22, "XX") { return 129; }
    if not date_fthrows(dec22, "XXXX") { return 130; }
    if not date_fthrows(dec22, "HH") { return 131; }
    if not date_fthrows(dec22, "S") { return 132; }
    if not date_fthrows(dec22, "T") { return 133; }
    if not date_fthrows(dec22, "Q") { return 134; }
    if not date_fthrows(dec22, "a") { return 135; }
    if not date_fthrows(dec22, "h") { return 136; }
    if not date_fthrows(dec22, "Y") { return 137; }
    if not date_fthrows(dec22, "w") { return 138; }
    if not date_fthrows(dec22, "G") { return 139; }
    if not time_fthrows(Time.from_hms(8, 4, 5), "yyyy") { return 140; }
    if not time_fthrows(Time.from_hms(8, 4, 5), "HHH") { return 141; }
    if not time_fthrows(Time.from_hms(8, 4, 5), "HH:mm:ss.SSSSSSS") { return 142; }
    if not time_fthrows(Time.from_hms(8, 4, 5), "XXX") { return 143; }
    if not ts_fthrows(Timestamp(), "SSSSSSS") { return 144; }
    if Timestamp().to_string("XXX XXX") != "Z Z" { return 145; }
    if not nano_fthrows(NanoTimestamp(), "SSSSSSSSSS") { return 146; }
    if not dt_pthrows("2026-12-22 08:04:05+00:00", "yyyy-MM-dd HH:mm:ssXXX") { return 147; }

    // --- strict parse pattern rejection: completeness ---
    if not date_pthrows("2026", "yyyy") { return 150; }
    if not date_pthrows("12-22", "MM-dd") { return 151; }
    if not date_pthrows("2026-22", "yyyy-dd") { return 152; }
    if not date_pthrows("2026-12", "yyyy-MM") { return 153; }
    if not date_pthrows("356", "DDD") { return 154; }
    if not time_pthrows("08:04:05", "HH:mm") { return 155; }
    if not time_pthrows("08:04:05", "HH:ss") { return 156; }
    if not time_pthrows("08:04:05", "mm:ss") { return 157; }
    if not dt_pthrows("2026-12-22", "yyyy-MM-dd") { return 159; }
    if not dt_pthrows("08:04:05", "HH:mm:ss") { return 160; }
    if not dt_pthrows("2026-12-22 08:04", "yyyy-MM-dd HH:mm") { return 161; }
    if not ts_pthrows("2026-12-22 08:04:05", "yyyy-MM-dd HH:mm") { return 162; }
    if not ts_pthrows("+08:00", "XXX") { return 163; }

    // --- strict parse pattern rejection: adjacency ---
    if not date_pthrows("20261222", "yyyyMd") { return 170; }
    if not date_pthrows("2026-1222", "yyyy-Md") { return 171; }
    if not date_pthrows("202612-22", "yyyyM-dd") { return 172; }
    if not date_pthrows("2026-1222", "yyyy-MMd") { return 173; }
    if not date_pthrows("2026-356", "yyyyD") { return 174; }
    if not time_pthrows("080405", "Hmmss") { return 175; }
    if not time_pthrows("080405", "HHmss") { return 176; }
    if not time_pthrows("08:04:51", "HH:mm:sS") { return 177; }
    if not time_pthrows("080405", "Hms") { return 178; }
    if not dt_pthrows("2026-12-22 8:45", "yyyy-MM-dd H:ms") { return 179; }

    // --- strict parse pattern rejection: D mixing and duplicates ---
    if not date_pthrows("2026-356-12", "yyyy-DDD-MM") { return 185; }
    if not date_pthrows("2026-12-356", "yyyy-MM-DDD") { return 186; }
    if not date_pthrows("2026-356-22", "yyyy-DDD-dd") { return 187; }
    if not date_pthrows("2026-356-12-22", "yyyy-DDD-MM-dd") { return 188; }
    if not date_pthrows("2026-12-22-12", "yyyy-MM-dd-MM") { return 189; }
    if not date_pthrows("2026-12-22-22", "yyyy-MM-dd-dd") { return 190; }
    if not date_pthrows("2026-356-356", "yyyy-DDD-DDD") { return 191; }
    if not date_pthrows("2026-356-356", "yyyy-DDD-D") { return 192; }
    if not time_pthrows("08040508", "HHmmssHH") { return 193; }
    if not time_pthrows("08040504", "HHmmssmm") { return 194; }
    if not time_pthrows("080405.15", "HHmmss.SS S") { return 196; }
    if not ts_pthrows("1970-01-01 00:00:00Z+00:00", "yyyy-MM-dd HH:mm:ssXXX-XXX") { return 197; }

    // --- strict parse pattern rejection: malformed tokens and counts ---
    if not date_pthrows("2026-12-22", "yyyy-MM-ddT") { return 200; }
    if not date_pthrows("2026-12-22", "yyyy-MM-dd'") { return 201; }
    if not date_pthrows("2026-12-22", "yy-MM-dd") { return 202; }
    if not date_pthrows("2026-12-22", "yyyyy-MM-dd") { return 203; }
    if not date_pthrows("2026-12-22", "yyyy-MMM-dd") { return 204; }
    if not date_pthrows("2026-12-22", "yyyy-MM-dd-DDDD") { return 205; }
    if not date_pthrows("2026-12-22", "yyyy-MM-dd HH") { return 206; }
    if not time_pthrows("2026-12-22", "yyyy-MM-dd") { return 207; }
    if not time_pthrows("08:04:05", "HH:mm:ss SSSSSSS") { return 208; }
    if not nano_pthrows("1970-01-01 00:00:00", "yyyy-MM-dd HH:mm:ss.SSSSSSSSSS") { return 209; }
    if not ts_pthrows("1970-01-01 00:00:00", "yyyy-MM-dd HH:mm:ss.X") { return 210; }

    // --- parse error offsets: syntax and range ---
    if not date_err("2026-1", "yyyy-MM-dd", SYN, 6) { return 220; }
    if not date_err("2026--5", "yyyy-M-d", SYN, 5) { return 221; }
    if not date_err("202-01-01", "yyyy-MM-dd", SYN, 3) { return 222; }
    if not date_err("02026-01-01", "yyyy-MM-dd", SYN, 4) { return 223; }
    if not date_err("-123-01-01", "yyyy-MM-dd", SYN, 4) { return 224; }
    if not date_err("2026-12-22x", "yyyy-MM-dd", SYN, 10) { return 225; }
    if not date_err(" 2026-12-22", "yyyy-MM-dd", SYN, 0) { return 226; }
    if not date_err("2026-12-22 ", "yyyy-MM-dd", SYN, 10) { return 227; }
    if not date_err("2026年12月22X", "yyyy'年'MM'月'dd'日'", SYN, 14) { return 228; }
    if not date_err("+999999999-01-01", "yyyy-MM-dd", RNG, 0) { return 229; }
    if not date_err("22-13-2026", "dd-MM-yyyy", RNG, 3) { return 230; }
    if not date_err("2026-12-00", "yyyy-MM-dd", RNG, 8) { return 231; }
    if not date_err("2026-12-32", "yyyy-MM-dd", RNG, 8) { return 232; }
    if not time_err("60:04:08", "ss:mm:HH", RNG, 0) { return 233; }
    if not time_err("08:04:60", "HH:mm:ss", RNG, 6) { return 234; }
    if not dt_err("+999999999-01-01 00:00:00", "yyyy-MM-dd HH:mm:ss", RNG, 0) { return 235; }
    if not dt_err("2026-12-22T24:00:00", "yyyy-MM-dd'T'HH:mm:ss", RNG, 11) { return 236; }
    if not ts_err("2026-12-22 08:00:00+18:01", "yyyy-MM-dd HH:mm:ssXXX", RNG, 19) { return 237; }
    if not ts_err("2026-12-22 08:00:00-18:01", "yyyy-MM-dd HH:mm:ssXXX", RNG, 19) { return 238; }
    if not ts_err("2026-12-22 08:00:00+05:60", "yyyy-MM-dd HH:mm:ssXXX", RNG, 19) { return 239; }
    if not ts_err("2026-12-22 08:00:00z", "yyyy-MM-dd HH:mm:ssXXX", SYN, 19) { return 240; }
    if not ts_err("2026-12-22 08:00:00+0530", "yyyy-MM-dd HH:mm:ssXXX", SYN, 22) { return 241; }
    if not ts_err("2026-12-22 08:00:00+5:30", "yyyy-MM-dd HH:mm:ssXXX", SYN, 21) { return 242; }
    if not ts_err("2026-12-22 08:00:00", "yyyy-MM-dd HH:mm:ssXXX", SYN, 19) { return 243; }
    if not nano_err("+999999999-01-01 00:00:00", "yyyy-MM-dd HH:mm:ss", RNG, 0) { return 244; }
    if not ts_err("2026-12-22  08:00:00", "yyyy-MM-dd HH:mm:ss", SYN, 11) { return 245; }
    if not date_err("", "yyyy-MM-dd", SYN, 0) { return 246; }
    if not date_pthrows("", "") { return 247; }
    if not date_pthrows("hello", "'hello'") { return 248; }

    // --- Timestamp offset boundaries and conversion ---
    if Timestamp.parse("1970-01-01 18:00:00+18:00", "yyyy-MM-dd HH:mm:ssXXX").unwrap() != Timestamp() { return 250; }
    if Timestamp.parse("1970-01-01 00:00:00-18:00", "yyyy-MM-dd HH:mm:ssXXX").unwrap() != Timestamp.from_unix_seconds(64800) { return 251; }
    if Timestamp.parse("1970-01-01 00:00:00+00:00", "yyyy-MM-dd HH:mm:ssXXX").unwrap() != Timestamp() { return 252; }
    if Timestamp.parse("1970-01-01 00:00:00-00:00", "yyyy-MM-dd HH:mm:ssXXX").unwrap() != Timestamp() { return 253; }
    if Timestamp.parse("1970-01-01 00:00:00+05:30", "yyyy-MM-dd HH:mm:ssXXX").unwrap() != Timestamp.from_unix_seconds(-19800) { return 254; }
    if Timestamp.parse("1970-01-01 00:00:00-05:30", "yyyy-MM-dd HH:mm:ssXXX").unwrap() != Timestamp.from_unix_seconds(19800) { return 255; }
    if Timestamp.from_unix_seconds(-60).to_string("yyyy-MM-dd HH:mm:ss XXX", UtcOffset.from_seconds(3600)) != "1970-01-01 00:59:00 +01:00" { return 256; }
    if Timestamp.from_unix_microseconds(500000).to_string("HH:mm:ss.SSSSSS", UtcOffset.from_seconds(1)) != "00:00:01.500000" { return 257; }
    if Timestamp().to_string("HH:mm:ss.SSSSSS", UtcOffset.from_seconds(-1)) != "23:59:59.000000" { return 258; }
    if Timestamp().to_string("yyyy-MM-dd HH:mm:ss XXX", UtcOffset.from_seconds(64800)) != "1970-01-01 18:00:00 +18:00" { return 259; }
    if Timestamp().to_string("yyyy-MM-dd HH:mm:ss XXX", UtcOffset.from_seconds(-64800)) != "1969-12-31 06:00:00 -18:00" { return 260; }

    // --- Timestamp/NanoTimestamp overflow with offset ---
    Timestamp tmax = Timestamp.from_unix_microseconds(9223372036854775807);
    String tmaxText = tmax.to_string("yyyy-MM-dd HH:mm:ss.SSSSSS") + " -00:01";
    if not ts_err(tmaxText, "yyyy-MM-dd HH:mm:ss.SSSSSS XXX", RNG, 0) { return 265; }
    NanoTimestamp nmax = NanoTimestamp.from_unix_nanoseconds(9223372036854775807);
    String nmaxText = nmax.to_string("yyyy-MM-dd HH:mm:ss.SSSSSSSSS") + " -00:01";
    if not nano_err(nmaxText, "yyyy-MM-dd HH:mm:ss.SSSSSSSSS XXX", RNG, 0) { return 266; }
    if not ts_offset_overflow(tmax, 1) { return 267; }
    if not ts_offset_overflow(Timestamp.from_unix_microseconds(-9223372036854775807 - 1), -1) { return 268; }

    // --- boundary round trips ---
    if Date.from_epoch_days(2147483647).to_string("yyyy-MM-dd").length() == 0 { return 270; }
    if not date_roundtrip(2147483647) { return 271; }
    if not date_roundtrip(-2147483648) { return 272; }
    if not date_roundtrip(0) { return 273; }
    if not date_roundtrip(-1) { return 274; }
    if not ts_roundtrip(9223372036854775807) { return 275; }
    if not ts_roundtrip(-9223372036854775807 - 1) { return 276; }
    if not ts_roundtrip_doy(9223372036854775807) { return 277; }
    if not ts_roundtrip_doy(-9223372036854775807 - 1) { return 278; }
    if not nano_roundtrip(9223372036854775807) { return 281; }
    if not nano_roundtrip(-9223372036854775807 - 1) { return 282; }

    // --- deterministic pseudo-random round trips ---
    long seed = 12345;
    int i = 0;
    while i < 200 {
        seed = (seed * 1103515245 + 12345) % 2147483648;
        const long centered = seed - 1073741824;
        const long micros = centered * 1000000 + (seed % 1000000);
        if not ts_roundtrip(micros) { return 300; }
        if not ts_roundtrip_doy(micros) { return 301; }
        if not ts_roundtrip_compact(micros) { return 302; }
        long off = 0;
        const int pick = i % 6;
        if pick == 1 { off = 3600; }
        else if pick == 2 { off = -3600; }
        else if pick == 3 { off = 19800; }
        else if pick == 4 { off = -18000; }
        else if pick == 5 { off = 64800; }
        if not ts_roundtrip_offset(micros, off as int) { return 303; }
        if not nano_roundtrip(micros) { return 304; }
        if not nano_roundtrip_offset(micros, off as int) { return 305; }
        if not date_roundtrip(centered * 2) { return 306; }
        if not date_roundtrip_doy(centered * 2) { return 308; }
        DateTime dt = DateTime.from_epoch_microseconds(micros);
        String dtext = dt.to_string("yyyy-MM-dd HH:mm:ss.SSSSSS");
        Result<DateTime, DateTimeParseError> dr = DateTime.parse(dtext, "yyyy-MM-dd HH:mm:ss.SSSSSS");
        if dr.is_err() or dr.unwrap() != dt { return 307; }
        i += 1;
    }

    // --- local-time path: DateTime.parse + UtcOffset equals offset-token parse ---
    Result<DateTime, DateTimeParseError> local_r = DateTime.parse("2026-12-22 08:00:00", "yyyy-MM-dd HH:mm:ss");
    if local_r.is_err() { return 310; }
    Timestamp via_local = local_r.unwrap().to_timestamp(UtcOffset.from_seconds(19800));
    Timestamp via_pattern = Timestamp.parse("2026-12-22 08:00:00+05:30", "yyyy-MM-dd HH:mm:ssXXX").unwrap();
    if via_local != via_pattern { return 311; }

    // SAFETY: the test driver writes to stdout through C stdio.
    unsafe {
        puts(c"pattern format edge ok");
        puts(c"pattern parse edge ok");
        puts(c"pattern roundtrip ok");
        puts(c"pattern errors edge ok");
        puts(c"pattern strict edge ok");
        puts(c"std datetime pattern edge ok");
    }
    return 0;
}
