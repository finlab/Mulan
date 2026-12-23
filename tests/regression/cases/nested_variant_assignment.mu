// nested_variant_assignment — assignment of variants whose payload is another variant
// with lifecycle hooks goes through the derived variant assignment hook.
unit nested_variant_assignment;

use cstd.stdio;
use std.option;
use std.result;
use std.string;

String payload() { return "0123456789abcdefghijklmnopqrstuvwxyz".repeat(4); }

int main() {
    Option<Option<String>> o = Some(Some(payload()));
    int ok = 0;
    if o.is_some() { ok += 1; }
    o = Some(Some(payload()));
    if o.is_some() { ok += 1; }
    o = None;
    if o.is_none() { ok += 1; }
    o = Some(None);
    if o.is_some() { ok += 1; }
    Option<Option<String>> s = Some(Some(payload()));
    o = s;
    o = move s;
    if o.is_some() { ok += 1; }
    o = Option<Option<String>>();
    if o.is_none() { ok += 1; }
    Result<Option<String>, int> r = Ok(Some(payload()));
    r = Ok(None);
    if r.is_ok() { ok += 1; }
    r = Err(3);
    if r.is_err() { ok += 1; }
    Option<Option<int>> oi = Some(Some(5));
    oi = None;
    if oi.is_none() { ok += 1; }
    Option<Result<String, int>> ors = Some(Ok(payload()));
    ors = Some(Err(7));
    if ors.is_some() { ok += 1; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"ok=%d\n", ok); }
    return 0;
}
