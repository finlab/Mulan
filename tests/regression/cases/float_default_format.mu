unit float_default_format;

use cstd.stdio;
use std.string;
use std.fmt;

int main() {
    if std.fmt.to_string(0.1) != "0.1" { return 1; }
    if std.fmt.to_string(1e-20) != "1e-20" { return 2; }
    if std.fmt.to_string(1e20) != "1e+20" { return 3; }
    if std.fmt.to_string(1e300) != "1e+300" { return 4; }
    if std.fmt.to_string(1.0 / 3.0) != "0.3333333333333333" { return 5; }
    if f"{1e-20}" != "1e-20" { return 6; }
    float f = 0.1f;
    if std.fmt.to_string(f) != "0.1" { return 7; }
    if f"{f}" != "0.1" { return 8; }
    if f"{3.5:.3e}" != "3.500e+00" { return 9; }
    if f"{1.5:.2f}" != "1.50" { return 10; }
    if f"{1.5:g}" != "1.5" { return 11; }
    if f"{1.5:>8}" != "     1.5" { return 12; }
    // SAFETY: test driver writes only through C stdio.
    unsafe { puts(c"float default format ok"); }
    return 0;
}
