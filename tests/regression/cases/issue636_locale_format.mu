unit issue636_locale_format;

use cstd.stdio;
use cstd.locale;
use std.string;
use std.fmt;

int main() {
    // SAFETY: stdout only.
    unsafe {
        char* r = setlocale(LC_ALL, c"de-DE");
        if r == null { r = setlocale(LC_ALL, c"de_DE.UTF-8"); }
        if r == null { r = setlocale(LC_ALL, c"de_DE"); }
        if r == null {
            printf(c"locale unavailable\n");
            return 0;
        }
        printf(c"locale set\n");
    }
    double one_half = 1.5;
    double tiny = 0.1;
    double big = 1234.5;
    bool ok = true;
    if one_half.to_string() != "1.5" { ok = false; }
    if f"{one_half}" != "1.5" { ok = false; }
    if f"{one_half:f}" != "1.500000" { ok = false; }
    if f"{one_half:.2f}" != "1.50" { ok = false; }
    if tiny.to_string() != "0.1" { ok = false; }
    if big.to_string() != "1234.5" { ok = false; }
    // SAFETY: restore.
    unsafe { setlocale(LC_ALL, c"C"); }
    if ok {
        // SAFETY: stdout only.
        unsafe { printf(c"format ok\n"); }
    } else {
        // SAFETY: stdout only.
        unsafe { printf(c"format fail\n"); }
    }
    return 0;
}
