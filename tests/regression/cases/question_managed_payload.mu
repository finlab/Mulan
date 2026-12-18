unit question_managed_payload;

use cstd.stdio;
use std.option;
use std.result;

Result<int, String> get_int(bool ok) {
    if ok { return Result<int, String>.Ok(3); }
    return Result<int, String>.Err("x");
}

Result<int, String> run_int(bool ok) {
    int x = get_int(ok)?;
    return Result<int, String>.Ok(x + 1);
}

Result<String, int> get_str(bool ok) {
    if ok { return Result<String, int>.Ok("hello"); }
    return Result<String, int>.Err(7);
}

Result<String, int> run_str(bool ok) {
    String s = get_str(ok)?;
    return Result<String, int>.Ok(s);
}

Option<String> get_opt(bool ok) {
    if ok { return Option<String>.Some("hi"); }
    return Option<String>.None;
}

Option<String> run_opt(bool ok) {
    String s = get_opt(ok)?;
    return Option<String>.Some(s);
}

int main() {
    Result<int, String> r = run_int(true);
    int t = match r {
        Ok(n): { n }
        Err(e): { 0 }
    };
    if t != 4 { return 1; }
    Result<String, int> r1 = run_str(true);
    if not r1.is_ok() { return 2; }
    Result<String, int> r2 = run_str(false);
    if not r2.is_err() { return 3; }
    Option<String> o1 = run_opt(true);
    if not o1.is_some() { return 4; }
    Option<String> o2 = run_opt(false);
    if not o2.is_none() { return 5; }
    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"question managed payload ok"); }
    return 0;
}
