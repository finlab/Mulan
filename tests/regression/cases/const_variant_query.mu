unit const_variant_query;

use cstd.stdio;
use std.option;
use std.result;

int main() {
    Option<String> a = Option<String>.Some("x");
    if not a.is_some() { return 1; }
    if a.is_none() { return 2; }
    Option<String> d = Option<String>.None;
    if not d.is_none() { return 3; }
    if d.is_some() { return 4; }
    Result<String, int> r = Result<String, int>.Ok("y");
    if not r.is_ok() { return 5; }
    if r.is_err() { return 6; }
    Result<String, int> e = Result<String, int>.Err(4);
    if not e.is_err() { return 7; }
    if e.is_ok() { return 8; }
    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"const variant query ok"); }
    return 0;
}
