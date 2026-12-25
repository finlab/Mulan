unit value_to_string_basic;

use cstd.stdio;
use std.fmt;

int main() {
    char ch = 'A';
    short sh = -123;
    int it = 456789;
    long lo = -9876543210;
    isize iz = 42;
    byte by = 255;
    ushort us = 65535;
    uint ui = 4000000000;
    ulong ul = 18446744073709551615;
    usize uz = 77;
    bool bt = true;
    bool bf = false;
    float f32 = 1.5;
    double f64 = -0.25;
    String text = "hello";

    if ch.to_string() != "65" or std.fmt.to_string(ch) != "65" { return 1; }
    if sh.to_string() != "-123" or std.fmt.to_string(sh) != "-123" { return 2; }
    if it.to_string() != "456789" or std.fmt.to_string(it) != "456789" { return 3; }
    if lo.to_string() != "-9876543210" or std.fmt.to_string(lo) != "-9876543210" { return 4; }
    if iz.to_string() != "42" or std.fmt.to_string(iz) != "42" { return 5; }
    if by.to_string() != "255" or std.fmt.to_string(by) != "255" { return 6; }
    if us.to_string() != "65535" or std.fmt.to_string(us) != "65535" { return 7; }
    if ui.to_string() != "4000000000" or std.fmt.to_string(ui) != "4000000000" { return 8; }
    if ul.to_string() != "18446744073709551615" or std.fmt.to_string(ul) != "18446744073709551615" { return 9; }
    if uz.to_string() != "77" or std.fmt.to_string(uz) != "77" { return 10; }
    if bt.to_string() != "true" or std.fmt.to_string(bt) != "true" { return 11; }
    if bf.to_string() != "false" or std.fmt.to_string(bf) != "false" { return 12; }
    if f32.to_string() != "1.5" or std.fmt.to_string(f32) != "1.5" { return 13; }
    if f64.to_string() != "-0.25" or std.fmt.to_string(f64) != "-0.25" { return 14; }
    if text.to_string() != "hello" or std.fmt.to_string(text) != "hello" { return 15; }
    if f"{it}" != "456789" or f"{bt}" != "true" or f"{f64}" != "-0.25" { return 16; }
    // SAFETY: test-driver output through C stdio.
    unsafe { puts(c"value to_string basic ok"); }
    return 0;
}
