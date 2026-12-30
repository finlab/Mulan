unit std_datetime_pattern_contract;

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

bool date_fthrows(Date d, String pattern) {
    bool threw = false;
    // SAFETY: deliberate unrepresentable-field formatting probe.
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

bool dt_fthrows(DateTime dt, String pattern) {
    bool threw = false;
    // SAFETY: deliberate unrepresentable-field formatting probe.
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

int main() {
    const ErrKind SYN = ErrKind.Syntax;

    // --- DD is exactly two digits ---
    const Date leap_last = Date.from_ymd(2024, 12, 31);
    if leap_last.to_string("yyyy-D") != "2024-366" { return 1; }
    if leap_last.to_string("yyyy-DDD") != "2024-366" { return 2; }
    if not date_fthrows(leap_last, "yyyy-DD") { return 3; }
    if leap_last.to_string("yyyy-DDD").length() != 8 { return 4; }
    const Date doy_99 = Date.from_ymd(2024, 4, 8);
    if doy_99.to_string("yyyy-DD") != "2024-99" { return 5; }
    Result<Date, DateTimeParseError> dd_ok = Date.parse("2024-99", "yyyy-DD");
    if dd_ok.is_err() or dd_ok.unwrap() != doy_99 { return 6; }
    if not date_err("2024-366", "yyyy-DD", SYN, 7) { return 7; }
    if leap_last.to_string("yyyy-MM-dd") != "2024-12-31" { return 8; }

    // --- quoted literal digits next to yyyy ---
    const Date jan12 = Date.from_ymd(2026, 1, 12);
    String q0 = jan12.to_string("yyyy'0'MM-dd");
    if q0 != "2026001-12" { return 10; }
    Result<Date, DateTimeParseError> q0r = Date.parse(q0, "yyyy'0'MM-dd");
    if q0r.is_err() or q0r.unwrap() != jan12 { return 11; }
    String q12 = jan12.to_string("yyyy'12'MM-dd");
    if q12 != "20261201-12" { return 12; }
    Result<Date, DateTimeParseError> q12r = Date.parse(q12, "yyyy'12'MM-dd");
    if q12r.is_err() or q12r.unwrap() != jan12 { return 13; }
    Result<Date, DateTimeParseError> qesc = Date.parse("2026'01-12", "yyyy''MM-dd");
    if qesc.is_err() or qesc.unwrap() != jan12 { return 14; }
    Result<Date, DateTimeParseError> qx = Date.parse("2026x01-12", "yyyy'x'MM-dd");
    if qx.is_err() or qx.unwrap() != jan12 { return 15; }

    // --- expanded years cannot be adjacent to numeric tokens ---
    const Date far_future = Date.from_ymd(10000, 1, 2);
    const Date far_past = Date.from_ymd(-10000, 1, 2);
    if not date_fthrows(far_future, "yyyyMMdd") { return 20; }
    if not date_fthrows(far_past, "yyyyMMdd") { return 21; }
    if not date_fthrows(far_future, "yyyy'0'MMdd") { return 22; }
    if far_future.to_string("yyyy-MM-dd") != "+10000-01-02" { return 23; }
    Result<Date, DateTimeParseError> far_sep = Date.parse("+10000-01-02", "yyyy-MM-dd");
    if far_sep.is_err() or far_sep.unwrap() != far_future { return 24; }
    Result<Date, DateTimeParseError> fixed_y = Date.parse("+10000102", "yyyyMMdd");
    if fixed_y.is_err() or fixed_y.unwrap() != Date.from_ymd(1000, 1, 2) { return 25; }
    const Date neg1 = Date.from_ymd(-1, 12, 31);
    String neg_text = neg1.to_string("yyyyMMdd");
    if neg_text != "-00011231" { return 26; }
    Result<Date, DateTimeParseError> neg_r = Date.parse(neg_text, "yyyyMMdd");
    if neg_r.is_err() or neg_r.unwrap() != neg1 { return 27; }
    const DateTime far_dt = DateTime.from_ymd_hms(10000, 1, 2, 3, 4, 5);
    if not dt_fthrows(far_dt, "yyyyMMddHHmmss") { return 28; }

    // --- variable-width tokens cannot precede literal digits in parse patterns ---
    String ambiguous_text = jan12.to_string("yyyy-M1d");
    if ambiguous_text != "2026-1112" { return 30; }
    if not date_pthrows("2026-1112", "yyyy-M1d") { return 31; }
    if not date_pthrows("2026-1'1'2", "yyyy-M'1'd") { return 32; }
    if not date_pthrows("2026-112", "yyyy-M1d") { return 33; }
    if not time_pthrows("08:4105", "HH:m1ss") { return 34; }

    // SAFETY: the test driver writes to stdout through C stdio.
    unsafe {
        puts(c"dd contract ok");
        puts(c"quoted digit ok");
        puts(c"expanded adjacent ok");
        puts(c"variable width literal ok");
        puts(c"std datetime pattern contract ok");
    }
    return 0;
}
