unit option_result_expect;

use cstd.stdio;

int main() {
    Option<int> some = Some(7);
    if some.expect("must have value") != 7 { return 1; }
    Result<int, int> ok = Ok(5);
    if ok.expect("must be ok") != 5 { return 2; }
    Result<int, int> err = Err(9);
    if err.expect_error("must be err") != 9 { return 3; }

    Option<int> none = None;
    try {
        none.expect("missing number");
        return 4;
    } catch (ExpectationException e) {
        if e.message != "missing number" { return 5; }
    }

    Result<int, int> failed = Err(3);
    try {
        failed.expect("need ok");
        return 6;
    } catch (ExpectationException e) {
        if e.message != "need ok" { return 7; }
    }

    Result<int, int> good = Ok(8);
    try {
        good.expect_error("need error");
        return 8;
    } catch (ExpectationException e) {
        if e.message != "need error" { return 9; }
    }

    Option<int> lazy_none = None;
    try {
        lazy_none.expect(f"context {1}");
        return 10;
    } catch (ExpectationException e) {
        if e.message != "context 1" { return 11; }
    }

    Result<int, int> root_err = Err(1);
    try {
        root_err.expect("root catch");
        return 12;
    } catch (Exception e) {
    }

    Option<Box<int>> boxed = Some(Box<int>(11));
    Box<int> taken = (move boxed).expect("no box");
    if taken.value() != 11 { return 13; }

    Result<int, String> bad = Err("reason");
    if bad.expect_error("unused") != "reason" { return 14; }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"option result expect ok"); }
    return 0;
}
