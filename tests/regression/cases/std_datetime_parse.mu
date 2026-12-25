unit std_datetime_parse;

use cstd.stdio;
use std.time;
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

bool date_err(String text, ErrKind kind, isize offset) {
    Result<Date, DateTimeParseError> r = Date.parse(text);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

bool time_err(String text, ErrKind kind, isize offset) {
    Result<Time, DateTimeParseError> r = Time.parse(text);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

bool dt_err(String text, ErrKind kind, isize offset) {
    Result<DateTime, DateTimeParseError> r = DateTime.parse(text);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

bool ts_err(String text, ErrKind kind, isize offset) {
    Result<Timestamp, DateTimeParseError> r = Timestamp.parse(text);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

bool nano_err(String text, ErrKind kind, isize offset) {
    Result<NanoTimestamp, DateTimeParseError> r = NanoTimestamp.parse(text);
    if not r.is_err() { return false; }
    DateTimeParseError e = r.unwrap_error();
    return match_parse_error(e, kind, offset);
}

int main() {
    const ErrKind SYN = ErrKind.Syntax;
    const ErrKind RNG = ErrKind.Range;

    // --- Date parse ---
    Date d = Date.parse("1970-01-01").unwrap();
    if d != Date() or d.to_iso8601() != "1970-01-01" { return 1; }
    Date leap = Date.parse("2024-02-29").unwrap();
    if leap != Date.from_ymd(2024, 2, 29) { return 2; }
    if Date.parse("0000-02-29").unwrap() != Date.from_ymd(0, 2, 29) { return 3; }
    Date max4 = Date.parse("9999-12-31").unwrap();
    if max4.year() != 9999 or max4.to_iso8601() != "9999-12-31" { return 4; }
    Date exp_pos = Date.parse("+10000-01-01").unwrap();
    if exp_pos.year() != 10000 or exp_pos.to_iso8601() != "+10000-01-01" { return 5; }
    Date exp_neg = Date.parse("-0001-12-31").unwrap();
    if exp_neg.year() != -1 or exp_neg.to_iso8601() != "-0001-12-31" { return 6; }
    Date exp_neg2 = Date.parse("-12345-06-07").unwrap();
    if exp_neg2.year() != -12345 or exp_neg2.to_iso8601() != "-12345-06-07" { return 7; }
    if Date.parse("+0000-01-01").unwrap() != Date.from_ymd(0, 1, 1) { return 8; }
    if Date.parse("+12345-06-07").unwrap() != Date.from_ymd(12345, 6, 7) { return 9; }

    if not date_err("", SYN, 0) { return 10; }
    if not date_err("2024", SYN, 4) { return 11; }
    if not date_err("2024-01", SYN, 7) { return 12; }
    if not date_err("2024-1-01", SYN, 6) { return 13; }
    if not date_err("2024-01-0x", SYN, 9) { return 14; }
    if not date_err("2024-01-01x", SYN, 10) { return 15; }
    if not date_err(" 2024-01-01", SYN, 0) { return 16; }
    if not date_err("2024-01-01 ", SYN, 10) { return 17; }
    if not date_err("20240-01-01", SYN, 4) { return 18; }
    if not date_err("+123-01-01", SYN, 4) { return 19; }
    if not date_err("+-01-01", SYN, 1) { return 20; }
    if not date_err("2024/01/01", SYN, 4) { return 21; }
    if not date_err("2024-01_01", SYN, 7) { return 22; }

    if not date_err("2024-13-01", RNG, 5) { return 30; }
    if not date_err("2024-00-01", RNG, 5) { return 31; }
    if not date_err("2024-02-30", RNG, 8) { return 32; }
    if not date_err("2024-02-00", RNG, 8) { return 33; }
    if not date_err("2023-02-29", RNG, 8) { return 34; }
    if not date_err("1900-02-29", RNG, 8) { return 35; }
    if not date_err("2024-04-31", RNG, 8) { return 36; }
    if not date_err("+6000000-01-01", RNG, 0) { return 37; }
    if not date_err("+10000000000-01-01", RNG, 0) { return 38; }

    // --- Time parse ---
    Time tm = Time.parse("00:00:00").unwrap();
    if tm != Time() { return 40; }
    if Time.parse("23:59:59.999999").unwrap().to_microseconds() != 86399999999 { return 41; }
    Time frac = Time.parse("01:02:03.4").unwrap();
    if frac.microsecond() != 400000 or frac.to_iso8601() != "01:02:03.4" { return 42; }
    if Time.parse("01:02:03.400").unwrap().to_iso8601() != "01:02:03.4" { return 43; }
    if Time.parse("01:02:03.000001").unwrap().microsecond() != 1 { return 44; }
    if Time.parse("12:00:00.000000").unwrap().to_iso8601() != "12:00:00" { return 45; }
    if Time.parse("01:02:03.123456").unwrap().to_iso8601() != "01:02:03.123456" { return 46; }
    if Time.parse("23:59:59").unwrap().to_iso8601() != "23:59:59" { return 47; }

    if not time_err("", SYN, 0) { return 50; }
    if not time_err("1:00:00", SYN, 1) { return 51; }
    if not time_err("12:0:00", SYN, 4) { return 52; }
    if not time_err("12:00:0", SYN, 7) { return 53; }
    if not time_err("12-00-00", SYN, 2) { return 54; }
    if not time_err("12:00:00.", SYN, 9) { return 55; }
    if not time_err("12:00:00.x", SYN, 9) { return 56; }
    if not time_err("12:00:00.1234567", SYN, 15) { return 57; }
    if not time_err("12:00:00x", SYN, 8) { return 58; }
    if not time_err(" 12:00:00", SYN, 0) { return 59; }
    if not time_err("12:00:00.123456789", SYN, 15) { return 60; }
    if not time_err("000:00:00", SYN, 2) { return 61; }

    if not time_err("24:00:00", RNG, 0) { return 70; }
    if not time_err("23:60:00", RNG, 3) { return 71; }
    if not time_err("23:59:60", RNG, 6) { return 72; }
    if not time_err("99:00:00", RNG, 0) { return 73; }

    // --- DateTime parse ---
    if DateTime.parse("1970-01-01T00:00:00").unwrap() != DateTime() { return 80; }
    if DateTime.parse("2024-02-29T23:59:59.999999").unwrap() != DateTime.from_ymd_hms(2024, 2, 29, 23, 59, 59, 999999) { return 81; }
    DateTime dt_frac = DateTime.parse("2024-02-29T01:02:03.5").unwrap();
    if dt_frac.to_iso8601() != "2024-02-29T01:02:03.5" { return 82; }
    DateTime dt_exp = DateTime.parse("+12345-06-07T08:09:10.000001").unwrap();
    if dt_exp.to_iso8601() != "+12345-06-07T08:09:10.000001" { return 83; }
    DateTime dt_neg = DateTime.parse("-0001-12-31T23:59:59").unwrap();
    if dt_neg.to_iso8601() != "-0001-12-31T23:59:59" { return 84; }
    if DateTime.parse("0000-02-29T00:00:00").unwrap().year() != 0 { return 85; }
    if DateTime.parse("2024-01-01T00:00:00.000000").unwrap().to_iso8601() != "2024-01-01T00:00:00" { return 86; }

    if not dt_err("2024-01-01 00:00:00", SYN, 10) { return 90; }
    if not dt_err("2024-01-01t00:00:00", SYN, 10) { return 91; }
    if not dt_err("2024-01-01T00:00:00Z", SYN, 19) { return 92; }
    if not dt_err("2024-01-01T00:00:00+05:30", SYN, 19) { return 93; }
    if not dt_err("2024-01-01T00:00:00.1234567", SYN, 26) { return 94; }
    if not dt_err("2024-01-01T00:00:00x", SYN, 19) { return 95; }
    if not dt_err("2024-13-01T00:00:00", RNG, 5) { return 96; }
    if not dt_err("2024-01-01T24:00:00", RNG, 11) { return 97; }
    if not dt_err("+300000-01-01T00:00:00", RNG, 0) { return 98; }

    // --- Timestamp parse ---
    Timestamp ep = Timestamp.parse("1970-01-01T00:00:00Z").unwrap();
    if ep != Timestamp() or ep.to_iso8601() != "1970-01-01T00:00:00Z" { return 100; }
    if Timestamp.parse("1970-01-01T00:00:01Z").unwrap().unix_microseconds() != 1000000 { return 101; }
    Timestamp ts_frac = Timestamp.parse("1970-01-01T00:00:01.5Z").unwrap();
    if ts_frac.unix_microseconds() != 1500000 or ts_frac.to_iso8601() != "1970-01-01T00:00:01.5Z" { return 102; }
    Timestamp ts_off = Timestamp.parse("2024-01-01T05:30:00+05:30").unwrap();
    if ts_off != Timestamp.from_unix_seconds(1704067200) { return 103; }
    if ts_off.to_iso8601() != "2024-01-01T00:00:00Z" { return 104; }
    Timestamp ts_off2 = Timestamp.parse("2023-12-31T16:00:00-08:00").unwrap();
    if ts_off2 != ts_off { return 105; }
    if Timestamp.parse("1970-01-01T00:00:00.000000Z").unwrap().to_iso8601() != "1970-01-01T00:00:00Z" { return 106; }
    if Timestamp.parse("1970-01-01T00:00:00-00:00").unwrap() != Timestamp() { return 107; }
    if Timestamp.parse("1970-01-01T00:00:00+18:00").unwrap().unix_seconds() != -64800 { return 108; }
    if Timestamp.parse("1970-01-01T00:00:00-18:00").unwrap().unix_seconds() != 64800 { return 109; }
    if Timestamp.parse("1970-01-01T18:00:00+18:00").unwrap() != Timestamp() { return 110; }
    if Timestamp.parse("1970-01-01T00:00:01.123456+00:00").unwrap().unix_microseconds() != 1123456 { return 111; }
    if Timestamp.parse("+0000-01-01T00:00:00Z").unwrap().unix_seconds() >= 0 { return 112; }
    if Timestamp.parse("-0001-12-31T23:59:59.999999Z").unwrap().unix_microseconds() >= 0 { return 113; }

    if not ts_err("1970-01-01T00:00:00", SYN, 19) { return 120; }
    if not ts_err("1970-01-01T00:00:00X", SYN, 19) { return 121; }
    if not ts_err("1970-01-01T00:00:00z", SYN, 19) { return 122; }
    if not ts_err("1970-01-01T00:00:00.1234567Z", SYN, 26) { return 123; }
    if not ts_err("1970-01-01T00:00:00Zx", SYN, 20) { return 124; }
    if not ts_err("1970-01-01T00:00:00Z ", SYN, 20) { return 125; }
    if not ts_err("1970-01-01T00:00:00+5:30", SYN, 21) { return 126; }
    if not ts_err("1970-01-01T00:00:00+05:3", SYN, 24) { return 127; }
    if not ts_err("1970-01-01T00:00:00+0530", SYN, 22) { return 128; }
    if not ts_err("1970-01-01T00:00:00+18:00x", SYN, 25) { return 129; }
    if not ts_err("1970-01-01T00:00:00Z ", SYN, 20) { return 130; }
    if not ts_err("2024-13-01T00:00:00Z", RNG, 5) { return 131; }
    if not ts_err("1970-01-01T24:00:00Z", RNG, 11) { return 132; }
    if not ts_err("1970-01-01T00:00:00+19:00", RNG, 19) { return 133; }
    if not ts_err("1970-01-01T00:00:00+18:01", RNG, 19) { return 134; }
    if not ts_err("1970-01-01T00:00:00-19:00", RNG, 19) { return 135; }
    if not ts_err("1970-01-01T00:00:00+05:60", RNG, 19) { return 136; }
    if not ts_err("+300000-01-01T00:00:00Z", RNG, 0) { return 137; }

    // Timestamp formatting with offsets
    if Timestamp().to_iso8601(UtcOffset.from_seconds(19800)) != "1970-01-01T05:30:00+05:30" { return 140; }
    if Timestamp().to_iso8601(UtcOffset.from_seconds(-28800)) != "1969-12-31T16:00:00-08:00" { return 141; }
    if Timestamp().to_iso8601(UtcOffset.utc()) != "1970-01-01T00:00:00Z" { return 142; }
    if Timestamp.from_unix_microseconds(-1).to_iso8601(UtcOffset.from_seconds(19800)) != "1970-01-01T05:29:59.999999+05:30" { return 143; }
    if Timestamp().to_iso8601(UtcOffset.from_seconds(64800)) != "1970-01-01T18:00:00+18:00" { return 144; }
    if Timestamp.from_unix_microseconds(1500000).to_iso8601(UtcOffset.from_seconds(3600)) != "1970-01-01T01:00:01.5+01:00" { return 145; }
    if Timestamp.from_unix_microseconds(-1).to_iso8601() != "1969-12-31T23:59:59.999999Z" { return 146; }

    // --- NanoTimestamp parse ---
    NanoTimestamp n0 = NanoTimestamp.parse("1970-01-01T00:00:00Z").unwrap();
    if n0 != NanoTimestamp() or n0.to_iso8601() != "1970-01-01T00:00:00Z" { return 150; }
    NanoTimestamp n9 = NanoTimestamp.parse("1970-01-01T00:00:01.123456789Z").unwrap();
    if n9.unix_nanoseconds() != 1123456789 { return 151; }
    if n9.to_iso8601() != "1970-01-01T00:00:01.123456789Z" { return 152; }
    if NanoTimestamp.parse("1970-01-01T00:00:00.000000001Z").unwrap().unix_nanoseconds() != 1 { return 153; }
    NanoTimestamp n_off = NanoTimestamp.parse("1970-01-01T05:30:00.000000001+05:30").unwrap();
    if n_off.unix_nanoseconds() != 1 { return 154; }
    if NanoTimestamp.parse("1970-01-01T00:00:00.5Z").unwrap().unix_nanoseconds() != 500000000 { return 155; }
    if NanoTimestamp.parse("1970-01-01T00:00:00.000000000Z").unwrap().to_iso8601() != "1970-01-01T00:00:00Z" { return 156; }
    if NanoTimestamp.parse("1970-01-01T00:00:00.1234567Z").unwrap().unix_nanoseconds() != 123456700 { return 157; }
    if NanoTimestamp.parse("1970-01-01T00:00:00.120000000Z").unwrap().to_iso8601() != "1970-01-01T00:00:00.12Z" { return 158; }
    if NanoTimestamp.parse("1970-01-01T00:00:00.123456Z").unwrap().unix_nanoseconds() != 123456000 { return 159; }
    if NanoTimestamp.parse("2262-01-01T00:00:00Z").unwrap().to_iso8601() != "2262-01-01T00:00:00Z" { return 1599; }

    // --- NanoTimestamp invalid ---
    if not nano_err("1970-01-01T00:00:00", SYN, 19) { return 160; }
    if not nano_err("1970-01-01T00:00:00.1234567890Z", SYN, 29) { return 161; }
    if not nano_err("1970-01-01T00:00:00+19:00", RNG, 19) { return 162; }
    if not nano_err("1970-01-01T24:00:00Z", RNG, 11) { return 163; }
    if not nano_err("2300-01-01T00:00:00Z", RNG, 0) { return 164; }
    if not nano_err("2263-01-01T00:00:00Z", RNG, 0) { return 165; }
    if not nano_err("1676-01-01T00:00:00Z", RNG, 0) { return 166; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        puts(c"date parse ok");
        puts(c"time parse ok");
        puts(c"datetime parse ok");
        puts(c"timestamp parse ok");
        puts(c"nano parse ok");
        puts(c"std datetime parse ok");
    }
    return 0;
}
