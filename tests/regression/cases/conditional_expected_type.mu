// conditional_expected_type.mu — `?:` branches see the target type
unit conditional_expected_type;

use cstd.stdio;
use std.option;

Option<int> pick(bool c) {
    return if c { Some(1) } else { None };
}

int main() {
    Option<int> a = if true { Some(1) } else { None };
    Option<int> b = if false { Some(1) } else { None };
    int[] c = if true { [] } else { [1, 2] };
    int[] d = if false { [] } else { [1, 2] };
    int ok = 0;
    if a.is_some() and not b.is_some() { ok += 1; }
    if c.length() == 0 and d.length() == 2 { ok += 1; }
    Option<int> e = pick(true);
    if e.is_some() { ok += 1; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"ok=%d\n", ok); }
    return 0;
}
