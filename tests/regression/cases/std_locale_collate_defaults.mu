unit std_locale_collate_defaults;

use cstd.stdio;
use std.locale;
use std.locale.collate;
use std.unicode.collate;

int main() {
    if collate("a", "B") != -1 { return 1; }
    Result<Locale, LocaleParseError> parsed = Locale.parse("sv");
    if parsed.is_err() { return 2; }
    const Locale sv = parsed.unwrap();
    if sv.collate("z", "ä") != -1 { return 3; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"locale collate defaults ok"); }
    return 0;
}
