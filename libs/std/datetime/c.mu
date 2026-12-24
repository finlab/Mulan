// SPDX-License-Identifier: Apache-2.0
// Copyright 2026 Zhang Guolong

public unit;

use std.datetime;
use cstd.defs;

// std.datetime.c — minimal C99 <time.h> type bridge. This unit only maps
// `time_t` <-> `Timestamp` and `struct tm` <-> `DateTime`; it does not wrap the
// C time functions (gmtime/localtime/mktime/strftime/ctime stay in cstd.time)
// and does not perform timezone or normalization work.

public Timestamp from_time_t(cstd.defs.time_t seconds) {
    return Timestamp.from_unix_seconds(seconds);
}

public cstd.defs.time_t to_time_t(Timestamp timestamp) {
    return timestamp.unix_seconds();
}

public DateTime from_tm(const ref cstd.defs.tm value) {
    if value.tm_mon < 0 or value.tm_mon > 11 { throw new DateTimeException(); }
    if value.tm_mday < 1 or value.tm_mday > 31 { throw new DateTimeException(); }
    if value.tm_hour < 0 or value.tm_hour > 23 { throw new DateTimeException(); }
    if value.tm_min < 0 or value.tm_min > 59 { throw new DateTimeException(); }
    // C99 allows tm_sec == 60 for a leap second; this library has no leap-second
    // model, so reject it instead of silently normalizing to the next minute.
    if value.tm_sec < 0 or value.tm_sec > 59 { throw new DateTimeException(); }
    const long year = (value.tm_year as long) + 1900;
    if year < -2147483648 or year > 2147483647 { throw new DateTimeException(); }
    return DateTime.from_ymd_hms(year as int, value.tm_mon + 1, value.tm_mday,
                                 value.tm_hour, value.tm_min, value.tm_sec, 0);
}

// Zeroed, over-aligned scratch storage for a `tm` result. The generated
// `cstd.defs.tm` hides its trailing padding (private `_reserved`) on POSIX, so
// a cross-unit `tm()` default construction would be a private-field error;
// writing the public C fields through this storage avoids naming the padding
// while producing a fully zero-initialized C struct value.
private align(8) struct TmStorage {
    byte[64] data;
}

public cstd.defs.tm to_tm(DateTime value) {
    TmStorage raw = TmStorage();
    // SAFETY: TmStorage is at least as large/aligned as C tm; it is zeroed before public fields are written.
    unsafe {
        cstd.defs.tm* p = (&raw.data[0]) as cstd.defs.tm*;
        p->tm_sec = value.second();
        p->tm_min = value.minute();
        p->tm_hour = value.hour();
        p->tm_mday = value.day();
        p->tm_mon = value.month() - 1;
        p->tm_year = value.year() - 1900;
        p->tm_wday = (value.weekday() as int) % 7; // ISO Monday=1..Sunday=7 -> C Sunday=0
        p->tm_yday = value.day_of_year() - 1;
        p->tm_isdst = -1; // unknown: DateTime carries no timezone
        return *p;
    }
}
