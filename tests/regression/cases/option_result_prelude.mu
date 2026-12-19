unit option_result_prelude;

use cstd.stdio;

int main() {
    Option<int> some = Some(4);
    if not some.is_some() { return 1; }
    Option<int> mapped = some.map(lambda (int x) => x + 1);
    if mapped.unwrap() != 5 { return 2; }
    Result<int, int> ok = Result<int, int>.Ok(7);
    if not ok.is_ok() { return 3; }
    if (move ok).unwrap() != 7 { return 4; }
    Result<Void, int> empty = Result<Void, int>.Ok(Void());
    if (move empty).ok().is_none() { return 5; }
    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"option result prelude ok"); }
    return 0;
}
