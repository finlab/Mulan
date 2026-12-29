unit std_fmt_float;

use cstd.stdio;
use std.fmt;

int main() {
    if std.fmt.to_string(0.1) != "0.1" { return 1; }
    if std.fmt.to_string(1.5) != "1.5" { return 2; }
    if std.fmt.to_string(-2.5) != "-2.5" { return 3; }
    if std.fmt.to_string(0.0) != "0" { return 4; }
    if std.fmt.to_string(1e-20) != "1e-20" { return 5; }
    if std.fmt.to_string(1e20) != "1e+20" { return 6; }
    if std.fmt.to_string(3.141592653589793) != "3.141592653589793" { return 7; }
    if std.fmt.to_string(0.1f) != "0.1" { return 8; }
    if std.fmt.to_string(1.0f) != "1" { return 9; }

    const double d = 0.1;
    const float f = 0.1f;
    if f"{d}" != std.fmt.to_string(d) { return 10; }
    if f"{f}" != std.fmt.to_string(f) { return 11; }
    if f"{d:.3f}" != "0.100" { return 12; }
    if f"{d:>8.2f}" != "    0.10" { return 13; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"std fmt float ok"); }
    return 0;
}
