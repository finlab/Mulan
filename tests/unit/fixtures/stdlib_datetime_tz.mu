use std.datetime;
use std.datetime.tz;

int main() {
    Result<TimeZone, TimeZoneParseError> parsed = TimeZone.parse("Asia/Shanghai");
    if parsed.is_err() { return 1; }
    Timestamp instant = Timestamp.from_unix_seconds(1780315200);
    DateTime local = instant.to_datetime_in(parsed.unwrap());
    return (local.hour() - 20) as int;
}
