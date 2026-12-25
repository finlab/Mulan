unit stdlib_error_format;

use cstd.stdio;
use std.fmt;
use std.string;
use std.channel;
use std.datetime;
use std.datetime.tz;
use std.locale;
use std.fiber;
use std.thread;
use std.unicode.convert;

int main() {
    DateTimeParseError syn = DateTimeParseError.Syntax(3);
    if syn.describe() != "date-time syntax error at byte offset 3" { return 1; }
    DateTimeParseError rng = DateTimeParseError.Range(5);
    if rng.describe() != "date-time range error at byte offset 5" { return 2; }
    LocalDatetimeError gap = LocalDatetimeError.Nonexistent;
    if gap.describe() != "local date-time does not exist" { return 3; }
    LocalDatetimeError amb = LocalDatetimeError.Ambiguous(
        Timestamp.from_unix_microseconds(0), Timestamp.from_unix_microseconds(1));
    if not amb.describe().starts_with("local date-time is ambiguous between ") { return 4; }
    Utf8Error u = Utf8Error(byte_offset = 2);
    if f"{u}" != "invalid UTF-8 at byte offset 2" { return 5; }
    if u.describe() != f"{u}" { return 6; }
    Utf16Error u16 = Utf16Error(unit_index = 4);
    if f"{u16}" != "invalid UTF-16 at unit index 4" { return 7; }
    Utf32Error u32 = Utf32Error(unit_index = 6);
    if f"{u32}" != "invalid UTF-32 at unit index 6" { return 8; }
    TimeZoneParseError tze = TimeZoneParseError(id = "Mars/Base");
    if f"{tze}" != "unknown time zone 'Mars/Base'" { return 9; }
    LocaleParseError lpe = LocaleParseError(byte_offset = 7);
    if f"{lpe}" != "invalid locale tag at byte offset 7" { return 10; }
    SendError<int> se = SendError<int>(value = 42);
    if f"{se}" != "channel send failed: closed" { return 11; }
    if se.value != 42 { return 12; }
    TrySendError<int> tf = TrySendError<int>.Full(43);
    if describe(tf) != "channel send failed: full" { return 13; }
    TrySendError<int> tc = TrySendError<int>.Closed(44);
    if describe(tc) != "channel send failed: closed" { return 14; }
    ReceiveError re = ReceiveError();
    if f"{re}" != "channel receive failed: closed" { return 15; }
    if describe(TryReceiveError.Empty) != "channel receive failed: empty" { return 16; }
    if describe(TryReceiveError.Closed) != "channel receive failed: closed" { return 17; }
    FiberGroupError tge = new FiberGroupError();
    if not tge.is_empty() or tge.length() != 0 or f"{tge}" != "task group failed" { return 18; }
    JoinError je = new JoinError();
    if je.has_exception() or je.exception_type_name() != "" or f"{je}" != "thread join failed" { return 19; }
    if f"{syn}" != syn.describe() { return 20; }
    if std.fmt.to_string(rng) != rng.describe() { return 21; }
    if f"{gap}" != gap.describe() { return 22; }
    if f"{amb}" != amb.describe() { return 23; }
    if f"{tf}" != describe(tf) { return 24; }
    if std.fmt.to_string(tc) != describe(tc) { return 25; }
    if f"{TryReceiveError.Empty}" != describe(TryReceiveError.Empty) { return 26; }
    if std.fmt.to_string(TryReceiveError.Closed) != describe(TryReceiveError.Closed) { return 27; }
    // SAFETY: test-driver output through C stdio.
    unsafe { puts(c"stdlib error format ok"); }
    return 0;
}
