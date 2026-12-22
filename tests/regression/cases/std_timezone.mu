unit std_timezone;

use cstd.stdio;
use std.datetime;
use std.datetime.tz;

int off_sec(const ref TimeZone zone, Timestamp t) {
    return zone.offset_at(t).seconds();
}

int check_parse() {
    Result<TimeZone, TimeZoneError> parsed = TimeZone.parse("Asia/Shanghai");
    if parsed.is_err() { return 1; }
    const TimeZone shanghai = parsed.unwrap();
    if shanghai.id() != "Asia/Shanghai" { return 2; }

    parsed = TimeZone.parse("Asia/Calcutta");
    if parsed.is_err() { return 3; }
    const TimeZone calcutta = parsed.unwrap();
    if calcutta.id() != "Asia/Kolkata" { return 4; }
    parsed = TimeZone.parse("Asia/Kolkata");
    if parsed.is_err() { return 5; }
    const TimeZone kolkata = parsed.unwrap();
    if calcutta != kolkata or kolkata.id() != "Asia/Kolkata" { return 6; }

    parsed = TimeZone.parse("UTC");
    if parsed.is_err() { return 7; }
    if parsed.unwrap().id() != "Etc/UTC" { return 8; }
    parsed = TimeZone.parse("GMT");
    if parsed.is_err() { return 9; }
    if parsed.unwrap().id() != "Etc/GMT" { return 10; }

    parsed = TimeZone.parse("Not/A_Zone");
    if parsed.is_ok() { return 11; }
    TimeZoneError error = parsed.unwrap_error();
    if error.id != "Not/A_Zone" { return 12; }
    parsed = TimeZone.parse("");
    if parsed.is_ok() or parsed.unwrap_error().id != "" { return 13; }
    parsed = TimeZone.parse("asia/shanghai");
    if parsed.is_ok() { return 14; }
    parsed = TimeZone.parse("Asia/Shanghai ");
    if parsed.is_ok() { return 15; }
    if shanghai == kolkata { return 16; }
    if not (shanghai != kolkata) { return 17; }
    return 0;
}

int check_offsets() {
    Result<TimeZone, TimeZoneError> parsed = TimeZone.parse("Etc/UTC");
    if parsed.is_err() { return 1; }
    const TimeZone utc = parsed.unwrap();
    if off_sec(utc, Timestamp.from_unix_seconds(0)) != 0 { return 2; }
    if utc.is_dst_at(Timestamp.from_unix_seconds(1780315200)) { return 3; }

    parsed = TimeZone.parse("Asia/Shanghai");
    if parsed.is_err() { return 4; }
    const TimeZone shanghai = parsed.unwrap();
    if off_sec(shanghai, Timestamp.from_unix_seconds(1780315200)) != 28800 { return 5; }
    if shanghai.is_dst_at(Timestamp.from_unix_seconds(1780315200)) { return 6; }
    if off_sec(shanghai, Timestamp.from_unix_seconds(4102488000)) != 28800 { return 7; }

    parsed = TimeZone.parse("America/New_York");
    if parsed.is_err() { return 8; }
    const TimeZone new_york = parsed.unwrap();
    if off_sec(new_york, Timestamp.from_unix_seconds(1772953199)) != -18000 { return 9; }
    if new_york.is_dst_at(Timestamp.from_unix_seconds(1772953199)) { return 10; }
    if off_sec(new_york, Timestamp.from_unix_seconds(1772953200)) != -14400 { return 11; }
    if not new_york.is_dst_at(Timestamp.from_unix_seconds(1772953200)) { return 12; }
    if off_sec(new_york, Timestamp.from_unix_seconds(1772953201)) != -14400 { return 13; }
    if off_sec(new_york, Timestamp.from_unix_microseconds((1772953200 as long) * 1000000 - 1)) != -18000 { return 14; }
    if off_sec(new_york, Timestamp.from_unix_microseconds((1772953200 as long) * 1000000)) != -14400 { return 15; }
    if off_sec(new_york, Timestamp.from_unix_seconds(1793512799)) != -14400 { return 16; }
    if not new_york.is_dst_at(Timestamp.from_unix_seconds(1793512799)) { return 17; }
    if off_sec(new_york, Timestamp.from_unix_seconds(1793512800)) != -18000 { return 18; }
    if new_york.is_dst_at(Timestamp.from_unix_seconds(1793512800)) { return 19; }
    if off_sec(new_york, Timestamp.from_unix_seconds(1793512801)) != -18000 { return 20; }

    parsed = TimeZone.parse("Europe/London");
    if parsed.is_err() { return 21; }
    const TimeZone london = parsed.unwrap();
    if off_sec(london, Timestamp.from_unix_seconds(1774745999)) != 0 { return 22; }
    if off_sec(london, Timestamp.from_unix_seconds(1774746000)) != 3600 { return 23; }
    if not london.is_dst_at(Timestamp.from_unix_seconds(1774746000)) { return 24; }
    if off_sec(london, Timestamp.from_unix_seconds(1792889999)) != 3600 { return 25; }
    if off_sec(london, Timestamp.from_unix_seconds(1792890000)) != 0 { return 26; }
    if london.is_dst_at(Timestamp.from_unix_seconds(1792890000)) { return 27; }

    parsed = TimeZone.parse("Australia/Lord_Howe");
    if parsed.is_err() { return 28; }
    const TimeZone lord_howe = parsed.unwrap();
    if off_sec(lord_howe, Timestamp.from_unix_seconds(1791041399)) != 37800 { return 29; }
    if lord_howe.is_dst_at(Timestamp.from_unix_seconds(1791041399)) { return 30; }
    if off_sec(lord_howe, Timestamp.from_unix_seconds(1791041400)) != 39600 { return 31; }
    if not lord_howe.is_dst_at(Timestamp.from_unix_seconds(1791041400)) { return 32; }
    if off_sec(lord_howe, Timestamp.from_unix_seconds(1775314799)) != 39600 { return 33; }
    if off_sec(lord_howe, Timestamp.from_unix_seconds(1775314800)) != 37800 { return 34; }

    parsed = TimeZone.parse("Pacific/Apia");
    if parsed.is_err() { return 35; }
    const TimeZone apia = parsed.unwrap();
    if off_sec(apia, Timestamp.from_unix_seconds(1325239199)) != -36000 { return 36; }
    if off_sec(apia, Timestamp.from_unix_seconds(1325239200)) != 50400 { return 37; }
    if off_sec(apia, Timestamp.from_unix_seconds(1780315200)) != 46800 { return 38; }

    parsed = TimeZone.parse("Africa/Monrovia");
    if parsed.is_err() { return 39; }
    const TimeZone monrovia = parsed.unwrap();
    if off_sec(monrovia, Timestamp.from_unix_seconds(63593069)) != -2670 { return 40; }
    if off_sec(monrovia, Timestamp.from_unix_seconds(63593070)) != 0 { return 41; }
    if off_sec(monrovia, Timestamp.from_unix_seconds(-1604359013)) != -2588 { return 42; }
    if off_sec(monrovia, Timestamp.from_unix_seconds(-1604359012)) != -2670 { return 43; }
    return 0;
}

int check_future() {
    Result<TimeZone, TimeZoneError> parsed = TimeZone.parse("America/New_York");
    if parsed.is_err() { return 1; }
    const TimeZone new_york = parsed.unwrap();
    if off_sec(new_york, Timestamp.from_unix_seconds(4086590400)) != -14400 { return 2; }
    if not new_york.is_dst_at(Timestamp.from_unix_seconds(4086590400)) { return 3; }
    if off_sec(new_york, Timestamp.from_unix_seconds(4102488000)) != -18000 { return 4; }
    if new_york.is_dst_at(Timestamp.from_unix_seconds(4102488000)) { return 5; }

    parsed = TimeZone.parse("Europe/London");
    if parsed.is_err() { return 6; }
    const TimeZone london = parsed.unwrap();
    if off_sec(london, Timestamp.from_unix_seconds(4086590400)) != 3600 { return 7; }
    if not london.is_dst_at(Timestamp.from_unix_seconds(4086590400)) { return 8; }
    if off_sec(london, Timestamp.from_unix_seconds(4102488000)) != 0 { return 9; }
    if london.is_dst_at(Timestamp.from_unix_seconds(4102488000)) { return 10; }

    parsed = TimeZone.parse("Australia/Lord_Howe");
    if parsed.is_err() { return 11; }
    const TimeZone lord_howe = parsed.unwrap();
    if off_sec(lord_howe, Timestamp.from_unix_seconds(4102488000)) != 39600 { return 12; }
    if not lord_howe.is_dst_at(Timestamp.from_unix_seconds(4102488000)) { return 13; }

    parsed = TimeZone.parse("Asia/Shanghai");
    if parsed.is_err() { return 14; }
    const TimeZone shanghai = parsed.unwrap();
    if off_sec(shanghai, Timestamp.from_unix_seconds(4102488000)) != 28800 { return 15; }
    if shanghai.is_dst_at(Timestamp.from_unix_seconds(4102488000)) { return 16; }
    return 0;
}

int check_conversions() {
    Result<TimeZone, TimeZoneError> parsed = TimeZone.parse("America/New_York");
    if parsed.is_err() { return 1; }
    const TimeZone new_york = parsed.unwrap();
    parsed = TimeZone.parse("Asia/Shanghai");
    if parsed.is_err() { return 2; }
    const TimeZone shanghai = parsed.unwrap();

    const Timestamp noon_utc = Timestamp.from_unix_seconds(1780315200);
    DateTime local_ny = noon_utc.to_datetime_in(new_york);
    if local_ny.year() != 2026 or local_ny.month() != 6 or local_ny.day() != 1 or
       local_ny.hour() != 8 or local_ny.minute() != 0 or local_ny.second() != 0 {
        return 3;
    }
    const DateTime local_sh = noon_utc.to_datetime_in(shanghai);
    if local_sh.day() != 1 or local_sh.hour() != 20 { return 4; }

    Result<Timestamp, LocalDatetimeError> converted =
        DateTime.from_ymd_hms(2026, 6, 1, 12, 0, 0, 0).to_timestamp_in(new_york);
    if converted.is_err() { return 5; }
    const Timestamp instant = converted.unwrap();
    if instant.unix_seconds() != 1780329600 { return 6; }
    if instant.to_datetime_in(new_york) != DateTime.from_ymd_hms(2026, 6, 1, 12, 0, 0, 0) {
        return 7;
    }

    converted = DateTime.from_ymd_hms(2026, 3, 8, 2, 30, 0, 0).to_timestamp_in(new_york);
    if converted.is_ok() { return 8; }
    LocalDatetimeError gap = converted.unwrap_error();
    if gap.kind != LocalDatetimeErrorKind.Nonexistent { return 9; }
    if gap.earlier.is_some() or gap.later.is_some() { return 10; }

    converted = DateTime.from_ymd_hms(2026, 11, 1, 1, 30, 0, 0).to_timestamp_in(new_york);
    if converted.is_ok() { return 11; }
    LocalDatetimeError overlap = converted.unwrap_error();
    if overlap.kind != LocalDatetimeErrorKind.Ambiguous { return 12; }
    Option<Timestamp> earlier_opt = overlap.earlier;
    Option<Timestamp> later_opt = overlap.later;
    if earlier_opt.is_none() or later_opt.is_none() { return 13; }
    const Timestamp earlier = earlier_opt.unwrap();
    const Timestamp later = later_opt.unwrap();
    if earlier.unix_seconds() != 1793511000 { return 14; }
    if later.unix_seconds() != 1793514600 { return 15; }
    if later.unix_microseconds() - earlier.unix_microseconds() != 3600000000 {
        return 16;
    }
    if earlier.to_datetime_in(new_york).hour() != 1 or earlier.to_datetime_in(new_york).minute() != 30 {
        return 17;
    }
    if later.to_datetime_in(new_york).hour() != 1 or later.to_datetime_in(new_york).minute() != 30 {
        return 18;
    }

    parsed = TimeZone.parse("Australia/Lord_Howe");
    if parsed.is_err() { return 19; }
    const TimeZone lord_howe = parsed.unwrap();
    converted = DateTime.from_ymd_hms(2026, 10, 4, 2, 15, 0, 0).to_timestamp_in(lord_howe);
    if converted.is_ok() or
       converted.unwrap_error().kind != LocalDatetimeErrorKind.Nonexistent {
        return 20;
    }
    converted = DateTime.from_ymd_hms(2026, 4, 5, 1, 30, 0, 0).to_timestamp_in(lord_howe);
    if converted.is_ok() { return 21; }
    LocalDatetimeError lh_overlap = converted.unwrap_error();
    if lh_overlap.kind != LocalDatetimeErrorKind.Ambiguous { return 22; }
    Option<Timestamp> lh_e = lh_overlap.earlier;
    Option<Timestamp> lh_l = lh_overlap.later;
    if lh_e.is_none() or lh_l.is_none() { return 23; }
    if lh_l.unwrap().unix_microseconds() - lh_e.unwrap().unix_microseconds() != 1800000000 {
        return 24;
    }

    parsed = TimeZone.parse("Pacific/Apia");
    if parsed.is_err() { return 25; }
    const TimeZone apia = parsed.unwrap();
    converted = DateTime.from_ymd_hms(2011, 12, 30, 12, 0, 0, 0).to_timestamp_in(apia);
    if converted.is_ok() or
       converted.unwrap_error().kind != LocalDatetimeErrorKind.Nonexistent {
        return 26;
    }

    parsed = TimeZone.parse("Africa/Monrovia");
    if parsed.is_err() { return 27; }
    const TimeZone monrovia = parsed.unwrap();
    const DateTime monrovia_local = DateTime.from_ymd_hms(1972, 1, 6, 12, 0, 0, 0);
    converted = monrovia_local.to_timestamp_in(monrovia);
    if converted.is_err() { return 28; }
    const Timestamp monrovia_instant = converted.unwrap();
    if monrovia_instant.to_datetime_in(monrovia) != monrovia_local { return 29; }
    if off_sec(monrovia, monrovia_instant) != -2670 { return 30; }
    return 0;
}

int check_local() {
    const TimeZone local = TimeZone.local();
    const String local_id = local.id();
    if local_id.is_empty() { return 1; }
    Result<TimeZone, TimeZoneError> parsed = TimeZone.parse(local_id);
    if parsed.is_err() { return 2; }
    const TimeZone reparsed = parsed.unwrap();
    if reparsed != local or reparsed.id() != local_id { return 3; }

    const Timestamp instant = Timestamp.from_unix_seconds(1780315200);
    const int local_offset = local.offset_at(instant).seconds();
    if local_offset < -64800 or local_offset > 64800 { return 4; }
    if instant.to_local_datetime() != instant.to_datetime_in(local) { return 5; }

    const DateTime civil = DateTime.from_ymd_hms(2026, 6, 1, 12, 0, 0, 0);
    Result<Timestamp, LocalDatetimeError> converted = from_local_datetime(civil);
    if converted.is_err() { return 6; }
    if converted.unwrap().to_local_datetime() != civil { return 7; }
    return 0;
}

int main() {
    int code = check_parse();
    if code != 0 { return code; }
    code = check_offsets();
    if code != 0 { return code * 100 + 1; }
    code = check_future();
    if code != 0 { return code * 100 + 2; }
    code = check_conversions();
    if code != 0 { return code * 100 + 3; }
    code = check_local();
    if code != 0 { return code * 100 + 4; }

    // SAFETY: the test driver only writes literal text to stdout through C stdio.
    unsafe {
        puts(c"std_timezone: parse ok");
        puts(c"std_timezone: offsets ok");
        puts(c"std_timezone: future ok");
        puts(c"std_timezone: conversions ok");
        puts(c"std_timezone: local ok");
        puts(c"std_timezone ok");
    }
    return 0;
}
