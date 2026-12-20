// use_group_rel — relative grouped use from the entry unit directory.
unit use_group_rel;

use cstd.stdio;
use .pkg.{a, b};

int main() {
    if A_VALUE + B_VALUE != 9 { return 1; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"use group rel ok"); }
    return 0;
}
