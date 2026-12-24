unit std_datetime;

use cstd.stdio;
use std.time;
use std.datetime;

DateTime make_ymd(int y, int m, int d) {
    return DateTime.from_ymd_hms(y, m, d);
}

int main() {
    // --- UtcOffset ---
    UtcOffset zero = UtcOffset();
    if zero != UtcOffset.utc() { return 1; }
    if zero.seconds() != 0 { return 2; }
    UtcOffset east = UtcOffset.from_seconds(19800);
    if east.seconds() != 19800 or east == zero { return 3; }
    if UtcOffset.from_seconds(64800).seconds() != 64800 { return 4; }
    if UtcOffset.from_seconds(-64800).seconds() != -64800 { return 5; }
    bool threw = false;
    // SAFETY: deliberate invalid-offset probe.
    unsafe {
        try {
            UtcOffset bad = UtcOffset.from_seconds(64801);
            if bad.seconds() == 0 { return 6; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 7; }

    // --- Date ---
    Date epoch = Date();
    if epoch.to_epoch_days() != 0 { return 10; }
    if epoch.year() != 1970 or epoch.month() != 1 or epoch.day() != 1 { return 11; }
    if epoch.weekday() != Weekday.Thursday { return 12; }
    if epoch.day_of_year() != 1 or epoch.is_leap_year() { return 13; }

    Date before = Date.from_epoch_days(-1);
    if before.year() != 1969 or before.month() != 12 or before.day() != 31 { return 14; }
    if before.weekday() != Weekday.Wednesday { return 15; }
    if before.to_epoch_days() != -1 { return 16; }
    if not (before < epoch) or not (epoch > before) or before == epoch { return 17; }

    Date leap_day = Date.from_ymd(2024, 2, 29);
    if leap_day.year() != 2024 or leap_day.month() != 2 or leap_day.day() != 29 { return 18; }
    if not leap_day.is_leap_year() or leap_day.day_of_year() != 60 { return 19; }
    if leap_day.weekday() != Weekday.Thursday { return 20; }
    if Date.from_ymd(2000, 2, 29).day() != 29 { return 21; }
    if not Date.from_ymd(2000, 1, 1).is_leap_year() { return 22; }
    if Date.from_ymd(1900, 2, 28).day_of_year() != 59 { return 23; }
    if Date.from_ymd(1900, 3, 1).day_of_year() != 60 { return 24; }
    if Date.from_ymd(1900, 1, 1).is_leap_year() { return 25; }
    if Date.from_ymd(0, 2, 29).day() != 29 { return 26; }

    threw = false;
    // SAFETY: deliberate invalid-date probe.
    unsafe {
        try {
            Date bad = Date.from_ymd(2023, 2, 29);
            if bad.day() == 0 { return 27; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 28; }

    threw = false;
    // SAFETY: deliberate invalid-date probe.
    unsafe {
        try {
            Date bad = Date.from_ymd(1900, 2, 29);
            if bad.day() == 0 { return 29; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 30; }

    threw = false;
    // SAFETY: deliberate invalid-date probe.
    unsafe {
        try {
            Date bad = Date.from_ymd(2024, 13, 1);
            if bad.day() == 0 { return 31; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 32; }

    threw = false;
    // SAFETY: deliberate invalid-date probe.
    unsafe {
        try {
            Date bad = Date.from_ymd(2024, 4, 31);
            if bad.day() == 0 { return 33; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 34; }

    threw = false;
    // SAFETY: deliberate invalid-date probe.
    unsafe {
        try {
            Date bad = Date.from_ymd(6000000, 1, 1);
            if bad.day() == 0 { return 35; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 36; }

    threw = false;
    // SAFETY: deliberate out-of-range epoch-days probe.
    unsafe {
        try {
            Date bad = Date.from_epoch_days(2147483648);
            if bad.day() == 0 { return 37; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 38; }
    if Date.from_epoch_days(-2147483648).to_epoch_days() != -2147483648 { return 39; }
    if Date.from_epoch_days(2147483647).to_epoch_days() != 2147483647 { return 40; }

    if (epoch + 30).to_epoch_days() != 30 { return 41; }
    if (epoch + 30) - 10 != epoch + 20 { return 42; }
    if not (Date.from_ymd(2000, 1, 1) < Date.from_ymd(2000, 1, 2)) { return 43; }
    if not (Date.from_ymd(2000, 1, 2) <= Date.from_ymd(2000, 1, 2)) { return 44; }

    Date jan31 = Date.from_ymd(2024, 1, 31);
    Date feb29 = jan31.add_months(1);
    if feb29.year() != 2024 or feb29.month() != 2 or feb29.day() != 29 { return 45; }
    Date feb28 = Date.from_ymd(2023, 1, 31).add_months(1);
    if feb28.month() != 2 or feb28.day() != 28 { return 46; }
    Date mar31 = Date.from_ymd(2024, 3, 31);
    Date feb_m = mar31.add_months(-1);
    if feb_m.month() != 2 or feb_m.day() != 29 { return 47; }
    Date next_jan = jan31.add_months(12);
    if next_jan.year() != 2025 or next_jan.month() != 1 or next_jan.day() != 31 { return 48; }
    Date prev_dec = Date.from_ymd(2024, 1, 15).add_months(-13);
    if prev_dec.year() != 2022 or prev_dec.month() != 12 or prev_dec.day() != 15 { return 49; }
    Date clamped_year = Date.from_ymd(2024, 2, 29).add_years(1);
    if clamped_year.year() != 2025 or clamped_year.month() != 2 or clamped_year.day() != 28 { return 50; }
    Date kept_leap = Date.from_ymd(2024, 2, 29).add_years(4);
    if kept_leap.year() != 2028 or kept_leap.day() != 29 { return 51; }

    threw = false;
    // SAFETY: deliberate out-of-range add_days probe.
    unsafe {
        try {
            Date bad = Date.from_epoch_days(2147483647).add_days(1);
            if bad.day() == 0 { return 52; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 53; }

    threw = false;
    // SAFETY: deliberate out-of-range add_months probe.
    unsafe {
        try {
            Date bad = Date.from_ymd(5000000, 1, 1).add_months(100000000000000);
            if bad.day() == 0 { return 54; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 55; }

    Date y2000 = Date.from_ymd(2000, 1, 1);
    Date y3000 = Date.from_ymd(3000, 1, 1);
    if y2000.days_to(y3000) != 365243 { return 56; }
    if y3000.days_to(y2000) != -365243 { return 57; }
    if y2000.seconds_to(y3000) != 31556995200 { return 58; }
    double span_years = y2000.years_to(y3000);
    if span_years < 999.99 or span_years > 1000.01 { return 59; }
    if y2000.to_iso8601() != "2000-01-01" { return 60; }
    if before.to_iso8601() != "1969-12-31" { return 61; }
    if Date.from_ymd(12345, 6, 7).to_iso8601() != "+12345-06-07" { return 62; }
    if Date.from_ymd(-1, 12, 31).to_iso8601() != "-0001-12-31" { return 63; }
    if f"{y2000}" != "2000-01-01" { return 64; }

    // --- Time ---
    Time midnight = Time();
    if midnight.hour() != 0 or midnight.minute() != 0 or midnight.second() != 0 { return 70; }
    if midnight.microsecond() != 0 or midnight.to_microseconds() != 0 { return 71; }
    Time t = Time.from_hms(1, 2, 3, 4);
    if t.hour() != 1 or t.minute() != 2 or t.second() != 3 or t.microsecond() != 4 { return 72; }
    if t.to_microseconds() != 3723000004 { return 73; }
    if t.to_iso8601() != "01:02:03.000004" { return 74; }
    if Time.from_hms(23, 59, 59).to_iso8601() != "23:59:59" { return 75; }
    if not (midnight < t) or not (t <= t) or midnight == t { return 76; }
    if Time.from_microseconds(86399999999).to_iso8601() != "23:59:59.999999" { return 77; }
    if f"{t}" != "01:02:03.000004" { return 78; }

    threw = false;
    // SAFETY: deliberate invalid-time probe.
    unsafe {
        try {
            Time bad = Time.from_hms(24, 0, 0);
            if bad.hour() == 0 { return 79; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 80; }

    threw = false;
    // SAFETY: deliberate invalid-time probe.
    unsafe {
        try {
            Time bad = Time.from_hms(0, 60, 0);
            if bad.hour() == 0 { return 81; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 82; }

    threw = false;
    // SAFETY: deliberate invalid-time probe.
    unsafe {
        try {
            Time bad = Time.from_hms(0, 0, 60);
            if bad.hour() == 0 { return 83; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 84; }

    threw = false;
    // SAFETY: deliberate invalid-time probe.
    unsafe {
        try {
            Time bad = Time.from_hms(0, 0, 0, 1000000);
            if bad.hour() == 0 { return 85; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 86; }

    threw = false;
    // SAFETY: deliberate out-of-range microseconds probe.
    unsafe {
        try {
            Time bad = Time.from_microseconds(-1);
            if bad.hour() == 0 { return 87; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 88; }

    threw = false;
    // SAFETY: deliberate out-of-range microseconds probe.
    unsafe {
        try {
            Time bad = Time.from_microseconds(86400000000);
            if bad.hour() == 0 { return 89; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 90; }

    // --- DateTime ---
    DateTime civil_epoch = DateTime();
    if civil_epoch.epoch_microseconds() != 0 { return 100; }
    if civil_epoch.year() != 1970 or civil_epoch.month() != 1 or civil_epoch.day() != 1 { return 101; }
    if civil_epoch.hour() != 0 or civil_epoch.minute() != 0 or civil_epoch.second() != 0 { return 102; }
    if civil_epoch.microsecond() != 0 { return 103; }
    if civil_epoch.weekday() != Weekday.Thursday { return 104; }
    if civil_epoch.day_of_year() != 1 or civil_epoch.is_leap_year() { return 105; }
    if civil_epoch.to_iso8601() != "1970-01-01T00:00:00" { return 106; }
    if f"{civil_epoch}" != "1970-01-01T00:00:00" { return 107; }

    DateTime full = DateTime.from_ymd_hms(2024, 2, 29, 23, 59, 59, 999999);
    if full.year() != 2024 or full.month() != 2 or full.day() != 29 { return 108; }
    if full.hour() != 23 or full.minute() != 59 or full.second() != 59 or full.microsecond() != 999999 { return 109; }
    if full.weekday() != Weekday.Thursday or full.day_of_year() != 60 { return 110; }
    if not full.is_leap_year() { return 111; }
    if full.to_iso8601() != "2024-02-29T23:59:59.999999" { return 112; }
    DateTime from_parts = DateTime(Date.from_ymd(2024, 2, 29), Time.from_hms(23, 59, 59, 999999));
    if from_parts != full { return 113; }
    if full.date() != Date.from_ymd(2024, 2, 29) { return 114; }
    if full.time() != Time.from_hms(23, 59, 59, 999999) { return 115; }
    if DateTime.from_epoch_microseconds(full.epoch_microseconds()) != full { return 116; }
    if DateTime.from_ymd_hms(2000, 1, 1).to_iso8601() != "2000-01-01T00:00:00" { return 117; }
    if DateTime.from_ymd_hms(1970, 1, 1, 0, 0, 1, 500000).to_iso8601() != "1970-01-01T00:00:01.5" { return 118; }

    DateTime neg_one = DateTime.from_epoch_microseconds(-1);
    if neg_one.year() != 1969 or neg_one.month() != 12 or neg_one.day() != 31 { return 119; }
    if neg_one.hour() != 23 or neg_one.minute() != 59 or neg_one.second() != 59 { return 120; }
    if neg_one.microsecond() != 999999 { return 121; }
    if neg_one.weekday() != Weekday.Wednesday { return 122; }
    if neg_one.to_iso8601() != "1969-12-31T23:59:59.999999" { return 123; }

    threw = false;
    // SAFETY: deliberate invalid DateTime probe.
    unsafe {
        try {
            DateTime bad = DateTime.from_ymd_hms(2023, 2, 29);
            if bad.year() == 0 { return 124; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 125; }

    threw = false;
    // SAFETY: deliberate invalid DateTime probe.
    unsafe {
        try {
            DateTime bad = DateTime.from_ymd_hms(2024, 1, 1, 24);
            if bad.year() == 0 { return 126; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 127; }

    threw = false;
    // SAFETY: deliberate out-of-range DateTime probe (civil year beyond i64 microseconds).
    unsafe {
        try {
            DateTime bad = DateTime.from_ymd_hms(300000, 1, 1);
            if bad.year() == 0 { return 128; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 129; }

    threw = false;
    // SAFETY: deliberate out-of-range DateTime probe from a valid Date.
    unsafe {
        try {
            DateTime bad = DateTime(Date.from_ymd(-300000, 1, 1), Time());
            if bad.year() == 0 { return 130; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 131; }
    if DateTime.from_ymd_hms(197000, 1, 1).year() != 197000 { return 132; }

    DateTime dt_jan31 = DateTime.from_ymd_hms(2024, 1, 31, 12, 34, 56, 500000);
    DateTime dt_feb = dt_jan31.add_months(1);
    if dt_feb.month() != 2 or dt_feb.day() != 29 { return 133; }
    if dt_feb.hour() != 12 or dt_feb.minute() != 34 or dt_feb.second() != 56 or dt_feb.microsecond() != 500000 { return 134; }
    DateTime dt_feb28 = DateTime.from_ymd_hms(2023, 1, 31).add_months(1);
    if dt_feb28.month() != 2 or dt_feb28.day() != 28 { return 135; }
    DateTime dt_year = DateTime.from_ymd_hms(2024, 2, 29, 8, 0, 0).add_years(1);
    if dt_year.year() != 2025 or dt_year.month() != 2 or dt_year.day() != 28 { return 136; }
    if dt_year.hour() != 8 { return 137; }
    DateTime dt_next = dt_jan31.add_days(1);
    if dt_next.month() != 2 or dt_next.day() != 1 { return 138; }
    if dt_next.hour() != 12 or dt_next.microsecond() != 500000 { return 139; }
    if dt_jan31.add_days(-31).to_iso8601() != "2023-12-31T12:34:56.5" { return 140; }

    threw = false;
    // SAFETY: deliberate DateTime add_days overflow probe.
    unsafe {
        try {
            DateTime bad = DateTime.from_epoch_microseconds(9223372036854775807).add_days(1);
            if bad.year() == 0 { return 141; }
        } catch (DateTimeException e) {
            threw = true;
        }
    }
    if not threw { return 142; }

    // Duration rounding: half away from zero, then checked add.
    DateTime zero_dt = DateTime();
    if (zero_dt + Duration.from_nanoseconds(499)).epoch_microseconds() != 0 { return 143; }
    if (zero_dt + Duration.from_nanoseconds(500)).epoch_microseconds() != 1 { return 144; }
    if (zero_dt + Duration.from_nanoseconds(1500)).epoch_microseconds() != 2 { return 145; }
    if (zero_dt + Duration.from_nanoseconds(-499)).epoch_microseconds() != 0 { return 146; }
    if (zero_dt + Duration.from_nanoseconds(-500)).epoch_microseconds() != -1 { return 147; }
    if (zero_dt + Duration.from_nanoseconds(-1500)).epoch_microseconds() != -2 { return 148; }
    if (zero_dt - Duration.from_nanoseconds(500)).epoch_microseconds() != -1 { return 149; }
    if (zero_dt - Duration.from_nanoseconds(-500)).epoch_microseconds() != 1 { return 150; }
    if (zero_dt + Duration.from_nanoseconds(-9223372036854775807 - 1)).epoch_microseconds() != -9223372036854776 { return 151; }
    if (zero_dt + Duration()).epoch_microseconds() != 0 { return 152; }

    threw = false;
    // SAFETY: deliberate DateTime + Duration overflow probe.
    unsafe {
        try {
            DateTime bad = DateTime.from_epoch_microseconds(9223372036854775807) + Duration.from_seconds(1);
            if bad.year() == 0 { return 153; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 154; }

    threw = false;
    // SAFETY: deliberate DateTime - Duration overflow probe.
    unsafe {
        try {
            DateTime bad = DateTime.from_epoch_microseconds(-9223372036854775807 - 1) - Duration.from_seconds(1);
            if bad.year() == 0 { return 155; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 156; }

    threw = false;
    // SAFETY: deliberate DateTime difference overflow probe.
    unsafe {
        try {
            Duration bad = DateTime.from_epoch_microseconds(9223372036854775807) - DateTime.from_epoch_microseconds(-9223372036854775807 - 1);
            if bad.is_zero() { return 157; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 158; }

    // Boundary differences that must fit Duration: ±292 years minus a bit.
    DateTime span_a = DateTime.from_epoch_microseconds(0);
    DateTime span_b = DateTime.from_epoch_microseconds(9223372036854775);
    if (span_b - span_a).as_nanoseconds() != 9223372036854775000 { return 159; }
    if (span_a - span_b).as_nanoseconds() != -9223372036854775000 { return 160; }
    DateTime span_c = DateTime.from_epoch_microseconds(-9223372036854775);
    if (span_a - span_c).as_nanoseconds() != 9223372036854775000 { return 161; }

    DateTime d0 = make_ymd(1970, 1, 1);
    DateTime d_half = DateTime.from_epoch_microseconds(2500000);
    if d0.seconds_to(d_half) != 2 { return 162; }
    if d_half.seconds_to(d0) != -2 { return 163; }
    DateTime d_neg_half = DateTime.from_epoch_microseconds(-1500000);
    if d0.seconds_to(d_neg_half) != -1 { return 164; }
    if DateTime.from_epoch_microseconds(900000).seconds_to(DateTime.from_epoch_microseconds(1000000)) != 0 { return 165; }
    if DateTime.from_epoch_microseconds(1000000).seconds_to(DateTime.from_epoch_microseconds(900000)) != 0 { return 166; }
    if d0.days_to(make_ymd(1970, 1, 3)) != 2.0 { return 167; }
    double frac_days = d0.days_to(DateTime.from_epoch_microseconds(-3600000000));
    if frac_days >= 0.0 or frac_days < -0.05 or frac_days > -0.04 { return 168; }
    double frac_years = d0.years_to(DateTime.from_epoch_microseconds(86400000000));
    if frac_years <= 0.0 or frac_years > 0.01 { return 169; }

    // --- DateTime <-> Timestamp ---
    Timestamp t0 = Timestamp();
    if t0.unix_microseconds() != 0 or t0.unix_seconds() != 0 or t0.subsec_microseconds() != 0 { return 180; }
    if t0.to_utc_datetime() != civil_epoch { return 181; }
    Timestamp t_full = full.to_utc_timestamp();
    if t_full.to_utc_datetime() != full { return 182; }
    if t_full.to_datetime(UtcOffset.utc()) != full { return 183; }

    Timestamp t_0530 = Timestamp.from_unix_seconds(1704067200); // 2024-01-01T00:00:00Z
    DateTime in_0530 = t_0530.to_datetime(UtcOffset.from_seconds(19800));
    if in_0530.to_iso8601() != "2024-01-01T05:30:00" { return 184; }
    if in_0530.to_timestamp(UtcOffset.from_seconds(19800)) != t_0530 { return 185; }
    if t_0530.to_iso8601() != "2024-01-01T00:00:00Z" { return 186; }
    if t_0530.to_iso8601(UtcOffset.utc()) != "2024-01-01T00:00:00Z" { return 187; }
    if t_0530.to_iso8601(UtcOffset.from_seconds(19800)) != "2024-01-01T05:30:00+05:30" { return 188; }
    if t_0530.to_iso8601(UtcOffset.from_seconds(-28800)) != "2023-12-31T16:00:00-08:00" { return 189; }
    if t_0530.to_string() != "2024-01-01T00:00:00Z" { return 190; }
    if f"{t_0530}" != "2024-01-01T00:00:00Z" { return 191; }
    if t_0530.to_utc_datetime().to_iso8601() != "2024-01-01T00:00:00" { return 192; }

    // --- Timestamp numeric helpers ---
    Timestamp secs = Timestamp.from_unix_seconds(9223372036854);
    if secs.unix_seconds() != 9223372036854 { return 193; }
    threw = false;
    // SAFETY: deliberate from_unix_seconds overflow probe.
    unsafe {
        try {
            Timestamp bad = Timestamp.from_unix_seconds(9223372036855);
            if bad.unix_seconds() == 0 { return 194; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 195; }
    threw = false;
    // SAFETY: deliberate from_unix_seconds overflow probe (negative).
    unsafe {
        try {
            Timestamp bad = Timestamp.from_unix_seconds(-9223372036855);
            if bad.unix_seconds() == 0 { return 196; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 197; }

    Timestamp neg_ts = Timestamp.from_unix_microseconds(-1);
    if neg_ts.unix_seconds() != -1 or neg_ts.subsec_microseconds() != 999999 { return 198; }
    if neg_ts.to_iso8601() != "1969-12-31T23:59:59.999999Z" { return 199; }
    Timestamp neg_ts2 = Timestamp.from_unix_microseconds(-1500000);
    if neg_ts2.unix_seconds() != -2 or neg_ts2.subsec_microseconds() != 500000 { return 200; }
    if neg_ts2.to_iso8601() != "1969-12-31T23:59:58.5Z" { return 201; }

    Timestamp ts_round = Timestamp.from_unix_microseconds(100);
    if ts_round.add(Duration.from_nanoseconds(500)).unix_microseconds() != 101 { return 202; }
    if ts_round.add(Duration.from_nanoseconds(-500)).unix_microseconds() != 99 { return 203; }
    if ts_round.add(Duration.from_nanoseconds(-1500)).unix_microseconds() != 98 { return 204; }
    if ts_round.sub(Duration.from_nanoseconds(500)).unix_microseconds() != 99 { return 205; }
    if (ts_round + Duration.from_nanoseconds(2500)).unix_microseconds() != 103 { return 206; }
    if (ts_round - Duration.from_nanoseconds(2500)).unix_microseconds() != 97 { return 207; }
    if ts_round.add(Duration()).unix_microseconds() != 100 { return 208; }

    threw = false;
    // SAFETY: deliberate Timestamp + overflow probe.
    unsafe {
        try {
            Timestamp bad = Timestamp.from_unix_microseconds(9223372036854775807) + Duration.from_seconds(1);
            if bad.unix_seconds() == 0 { return 209; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 210; }

    threw = false;
    // SAFETY: deliberate Timestamp difference overflow probe.
    unsafe {
        try {
            Duration bad = Timestamp.from_unix_microseconds(9223372036854775807) - Timestamp.from_unix_microseconds(-9223372036854775807 - 1);
            if bad.is_zero() { return 211; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 212; }

    Timestamp ts_b = Timestamp.from_unix_microseconds(9223372036854775);
    if (ts_b - Timestamp()).as_nanoseconds() != 9223372036854775000 { return 213; }
    if (ts_round - ts_round) != Duration() { return 214; }

    threw = false;
    // SAFETY: deliberate to_datetime overflow probe.
    unsafe {
        try {
            DateTime bad = Timestamp.from_unix_microseconds(9223372036854775807).to_datetime(UtcOffset.from_seconds(3600));
            if bad.year() == 0 { return 215; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 216; }

    threw = false;
    // SAFETY: deliberate to_timestamp overflow probe.
    unsafe {
        try {
            Timestamp bad = DateTime.from_epoch_microseconds(-9223372036854775807 - 1).to_timestamp(UtcOffset.from_seconds(3600));
            if bad.unix_seconds() == 0 { return 217; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 218; }

    if (ts_round - ts_round + Duration.from_microseconds(9223372036854775)).as_nanoseconds() != 9223372036854775000 { return 219; }

    // Timestamp long-span helpers.
    Timestamp s0 = Timestamp();
    Timestamp s_half = Timestamp.from_unix_microseconds(2500000);
    if s0.seconds_to(s_half) != 2 { return 220; }
    if s_half.seconds_to(s0) != -2 { return 221; }
    if s0.seconds_to(Timestamp.from_unix_microseconds(-1500000)) != -1 { return 222; }
    if Timestamp.from_unix_microseconds(900000).seconds_to(Timestamp.from_unix_microseconds(1000000)) != 0 { return 223; }
    if Timestamp.from_unix_microseconds(1000000).seconds_to(Timestamp.from_unix_microseconds(900000)) != 0 { return 224; }
    if s0.days_to(Timestamp.from_unix_seconds(86400 * 3)) != 3.0 { return 225; }
    double ts_days = s0.days_to(Timestamp.from_unix_microseconds(-3600000000));
    if ts_days >= 0.0 or ts_days > -0.04 or ts_days < -0.05 { return 226; }
    double ts_years = s0.years_to(Timestamp.from_unix_seconds(86400));
    if ts_years <= 0.0 or ts_years > 0.01 { return 227; }

    // Timestamp <-> NanoTimestamp
    Timestamp bound_ts = Timestamp.from_unix_microseconds(9223372036854775);
    if bound_ts.to_nano_timestamp().unix_nanoseconds() != 9223372036854775000 { return 228; }
    if Timestamp.from_unix_microseconds(-9223372036854775).to_nano_timestamp().unix_nanoseconds() != -9223372036854775000 { return 229; }
    threw = false;
    // SAFETY: deliberate to_nano_timestamp overflow probe.
    unsafe {
        try {
            NanoTimestamp bad = Timestamp.from_unix_microseconds(9223372036854776).to_nano_timestamp();
            if bad.unix_nanoseconds() == 0 { return 230; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 231; }
    threw = false;
    // SAFETY: deliberate to_nano_timestamp overflow probe (negative).
    unsafe {
        try {
            NanoTimestamp bad = Timestamp.from_unix_microseconds(-9223372036854776).to_nano_timestamp();
            if bad.unix_nanoseconds() == 0 { return 232; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 233; }

    // --- NanoTimestamp ---
    NanoTimestamp n0 = NanoTimestamp();
    if n0.unix_nanoseconds() != 0 or n0.unix_seconds() != 0 or n0.subsec_nanoseconds() != 0 { return 240; }
    if n0.to_timestamp() != Timestamp() { return 241; }
    NanoTimestamp n1 = NanoTimestamp.from_unix_nanoseconds(1234567890123456789);
    if n1.unix_seconds() != 1234567890 or n1.subsec_nanoseconds() != 123456789 { return 242; }
    if n1.to_timestamp().unix_microseconds() != 1234567890123456 { return 243; }
    if n1.to_iso8601() != "2009-02-13T23:31:30.123456789Z" { return 244; }
    if n1.to_string() != "2009-02-13T23:31:30.123456789Z" { return 245; }
    if f"{n1}" != "2009-02-13T23:31:30.123456789Z" { return 246; }
    if NanoTimestamp.from_unix_nanoseconds(1500000000).to_iso8601() != "1970-01-01T00:00:01.5Z" { return 247; }
    if NanoTimestamp.from_unix_nanoseconds(-1).to_iso8601() != "1969-12-31T23:59:59.999999999Z" { return 248; }
    if NanoTimestamp.from_unix_nanoseconds(1000000000).to_iso8601() != "1970-01-01T00:00:01Z" { return 249; }
    if NanoTimestamp.from_unix_nanoseconds(-1).to_timestamp().unix_microseconds() != -1 { return 250; }
    if NanoTimestamp.from_unix_nanoseconds(-1).unix_seconds() != -1 { return 251; }
    if NanoTimestamp.from_unix_nanoseconds(-1).subsec_nanoseconds() != 999999999 { return 252; }
    if NanoTimestamp.from_unix_nanoseconds(-1000000001).unix_seconds() != -2 { return 253; }
    if NanoTimestamp.from_unix_nanoseconds(-1000000001).subsec_nanoseconds() != 999999999 { return 254; }
    if NanoTimestamp.from_unix_nanoseconds(-1000000001).to_timestamp().unix_microseconds() != -1000001 { return 255; }
    if NanoTimestamp.from_unix_nanoseconds(-999).to_timestamp().unix_microseconds() != -1 { return 256; }
    if NanoTimestamp.from_unix_nanoseconds(999).to_timestamp().unix_microseconds() != 0 { return 257; }
    if NanoTimestamp.from_unix_seconds(9223372036).unix_seconds() != 9223372036 { return 258; }

    threw = false;
    // SAFETY: deliberate from_unix_seconds overflow probe.
    unsafe {
        try {
            NanoTimestamp bad = NanoTimestamp.from_unix_seconds(9223372037);
            if bad.unix_seconds() == 0 { return 259; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 260; }

    if NanoTimestamp.from_unix_nanoseconds(5) + Duration.from_nanoseconds(7) == NanoTimestamp.from_unix_nanoseconds(12) { } else { return 261; }
    if NanoTimestamp.from_unix_nanoseconds(12) - Duration.from_nanoseconds(7) != NanoTimestamp.from_unix_nanoseconds(5) { return 262; }
    if NanoTimestamp.from_unix_nanoseconds(12) - NanoTimestamp.from_unix_nanoseconds(5) != Duration.from_nanoseconds(7) { return 263; }
    if NanoTimestamp.from_unix_nanoseconds(5) - NanoTimestamp.from_unix_nanoseconds(12) != Duration.from_nanoseconds(-7) { return 264; }
    if not (NanoTimestamp.from_unix_nanoseconds(5) < NanoTimestamp.from_unix_nanoseconds(12)) { return 265; }
    if NanoTimestamp.from_unix_nanoseconds(5) == NanoTimestamp.from_unix_nanoseconds(12) { return 266; }

    threw = false;
    // SAFETY: deliberate NanoTimestamp + overflow probe.
    unsafe {
        try {
            NanoTimestamp bad = NanoTimestamp.from_unix_nanoseconds(9223372036854775807) + Duration.from_nanoseconds(1);
            if bad.unix_nanoseconds() == 0 { return 267; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 268; }

    threw = false;
    // SAFETY: deliberate NanoTimestamp difference overflow probe.
    unsafe {
        try {
            Duration bad = NanoTimestamp.from_unix_nanoseconds(9223372036854775807) - NanoTimestamp.from_unix_nanoseconds(-9223372036854775807 - 1);
            if bad.is_zero() { return 269; }
        } catch (ArithmeticException e) {
            threw = true;
        }
    }
    if not threw { return 270; }

    if NanoTimestamp.from_unix_nanoseconds(9223372036854775807) - NanoTimestamp.from_unix_nanoseconds(0) != Duration.from_nanoseconds(9223372036854775807) { return 271; }
    if NanoTimestamp.from_unix_nanoseconds(-9223372036854775807 - 1) - NanoTimestamp.from_unix_nanoseconds(0) != Duration.from_nanoseconds(-9223372036854775807 - 1) { return 272; }

    NanoTimestamp ns0 = NanoTimestamp();
    if ns0.seconds_to(NanoTimestamp.from_unix_nanoseconds(2500000000)) != 2 { return 273; }
    if NanoTimestamp.from_unix_nanoseconds(2500000000).seconds_to(ns0) != -2 { return 274; }
    if ns0.seconds_to(NanoTimestamp.from_unix_nanoseconds(-1500000000)) != -1 { return 275; }
    if NanoTimestamp.from_unix_nanoseconds(900000000).seconds_to(NanoTimestamp.from_unix_nanoseconds(1000000000)) != 0 { return 276; }
    if NanoTimestamp.from_unix_nanoseconds(1000000000).seconds_to(NanoTimestamp.from_unix_nanoseconds(900000000)) != 0 { return 277; }
    if ns0.days_to(NanoTimestamp.from_unix_nanoseconds(172800000000000)) != 2.0 { return 278; }
    double nano_days = ns0.days_to(NanoTimestamp.from_unix_nanoseconds(-1800000000000));
    if nano_days >= 0.0 or nano_days > -0.02 or nano_days < -0.03 { return 279; }
    double nano_years = ns0.years_to(NanoTimestamp.from_unix_nanoseconds(86400000000000));
    if nano_years <= 0.0 or nano_years > 0.01 { return 280; }

    // --- Wall clock sanity ---
    Timestamp wall = Timestamp.now();
    // 2020-01-01T00:00:00Z is 1577836800; a plausible clock is later than that and not absurd.
    if wall.unix_seconds() < 1577836800 { return 290; }
    if wall.unix_seconds() > 4102444800 { return 291; } // before 2100-01-01
    NanoTimestamp wall_nano = NanoTimestamp.now();
    if wall_nano.unix_seconds() < 1577836800 { return 292; }
    if wall_nano.unix_nanoseconds() / 1000000000 != wall_nano.unix_seconds() { return 293; }
    long skew = wall.seconds_to(wall_nano.to_timestamp());
    if skew < -5 or skew > 5 { return 294; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        puts(c"calendar ok");
        puts(c"duration arithmetic ok");
        puts(c"conversions ok");
        puts(c"clock ok");
        puts(c"std datetime ok");
    }
    return 0;
}
