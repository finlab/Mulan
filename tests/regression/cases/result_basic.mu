unit result_basic;

use std.result;
use std.option;
use cstd.stdio;

Result<int, int> divide(int a, int b) {
    if b == 0 { return Err(-1); }
    return Ok(a / b);
}

int double_it(int x) { return x * 2; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Result<int, int> good = divide(10, 2);
        Result<int, int> bad = divide(10, 0);
        int good_ok = if good.is_ok() { 1 } else { 0 };
        int bad_err = if bad.is_err() { 1 } else { 0 };
        printf(c"%d %d %d %d\n", good_ok, bad_err, good.unwrap_or(0), bad.unwrap_or(0));

        // The error value is data, not just a flag.
        int why = match bad {
            Ok(v): v;
            Err(e): e;
        };
        printf(c"%d\n", why);

        // Bridging to Option is a match; the helper set stays small.
        Option<int> opt = match good {
            Ok(v): Some(v);
            Err(e): None;
        };
        printf(c"%d\n", opt.unwrap_or(-9));

        // map transforms Ok and preserves Err; Err can be transformed by a match.
        Result<int, int> mapped_ok = good.map(double_it);
        Result<int, int> mapped_err = match bad {
            Ok(v): Ok(v);
            Err(e): Err(e * 2);
        };
        printf(c"%d %d\n", mapped_ok.unwrap_or(0), mapped_err.unwrap_or(0));

        int value = match good {
            Ok(v): v;
            Err(e): -1;
        };
        printf(c"%d\n", value);
    }
    return 0;
}