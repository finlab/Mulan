unit std_fmt_xunit;

use cstd.stdio;
use std.string;
use std.fmt;
use geo.api;

String render<T>(T value) where T: IFormattable {
    return value.to_string();
}

int main() {
    Point p = Point(1, 2);
    if f"{p}" != "(1,2)" { return 1; }
    if f"{p:>8}" != "   (1,2)" { return 2; }
    if std.fmt.to_string(p) != "(1,2)" { return 3; }
    if render(p) != "(1,2)" { return 4; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"std fmt xunit ok"); }
    return 0;
}
