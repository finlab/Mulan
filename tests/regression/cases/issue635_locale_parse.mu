unit issue635_locale_parse;

use cstd.stdio;
use cstd.locale;
use std.parse;
use std.string;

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
    bool ok = true;
    match parse_float("1.5") {
        Ok(v): { if v != 1.5 { ok = false; } }
        Err(_): { ok = false; }
    }
    match parse_float("-0.25") {
        Ok(v): { if v != -0.25 { ok = false; } }
        Err(_): { ok = false; }
    }
    match parse_float("1e3") {
        Ok(v): { if v != 1000.0 { ok = false; } }
        Err(_): { ok = false; }
    }
    match parse_float("1.5x") {
        Ok(_): { ok = false; }
        Err(_): { }
    }
    // SAFETY: restore.
    unsafe { setlocale(LC_ALL, c"C"); }
    if ok {
        // SAFETY: stdout only.
        unsafe { printf(c"parse ok\n"); }
    } else {
        // SAFETY: stdout only.
        unsafe { printf(c"parse fail\n"); }
    }
    return 0;
}
