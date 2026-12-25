unit issue455_locale_offsets;

use cstd.stdio;
use std.locale;

void show(int id, String tag) {
    Result<Locale, LocaleParseError> r = Locale.parse(tag);
    match r {
        Ok(v): {
            // SAFETY: the test prints through C stdio.
            unsafe { printf(c"%d ok\n", id); }
        }
        Err(e): {
            // SAFETY: the test prints through C stdio.
            unsafe { printf(c"%d err %lld\n", id, e.byte_offset as long); }
        }
    }
}

int main() {
    show(1, "en-Latn-US-extra");
    show(2, "en-Latn-");
    show(4, "en-");
    show(3, "en-Latn-US-");
    return 0;
}
