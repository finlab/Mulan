unit result_void;

use std.result;
use cstd.stdio;

Result<Void, int> complete(bool ok) {
    if ok {
        Void done = Result<Void, int>.Ok(Void())?;
        return Ok(done);
    }
    Void missing = Result<Void, int>.Err(7)?;
    return Ok(missing);
}

int five(Void value) { return 5; }

int main() {
    Result<Void, int> ok = complete(true);
    Result<Void, int> bad = complete(false);
    if not ok.is_ok() { return 1; }
    if not bad.is_err() { return 2; }
    int err = match bad {
        Ok(_): -1;
        Err(e): e;
    };
    if err != 7 { return 3; }
    if sizeof(Void) != 0 { return 4; }
    if alignof(Void) != 1 { return 5; }
    Result<Void, int> fresh = Result<Void, int>();
    if not fresh.is_ok() { return 6; }
    Result<int, int> mapped = ok.map(lambda (Void value) => five(value));
    if mapped.unwrap_or(-1) != 5 { return 7; }
    Void got = (move ok).unwrap();
    if five(got) != 5 { return 8; }
    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"result void ok"); }
    return 0;
}
