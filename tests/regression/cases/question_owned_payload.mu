unit question_owned_payload;

// `?` moves the selected payload out of an owned scrutinee copy (lvalue, prvalue, parameter).
use cstd.stdio;
use std.option;
use std.result;
use std.string;

String payload() { return "0123456789abcdefghijklmnopqrstuvwxyz".repeat(4); }

Option<String> from_local() {
    Option<String> a = Some(payload());
    String s = a?;
    return Some(move s);
}

Option<String> from_prvalue() {
    String s = Some(payload())?;
    return Some(move s);
}

Option<String> from_param(Option<String> p) {
    String s = p?;
    return Some(move s);
}

Result<String, int> result_ok() {
    Result<String, int> r = Ok(payload());
    String s = r?;
    return Ok(move s);
}

Option<int> early_none() {
    Option<int> a = None;
    int v = a?;
    return Some(v);
}

int main() {
    Option<String> a = from_local();
    Option<String> b = from_prvalue();
    Option<String> c = from_param(Some(payload()));
    Option<String> p = Some(payload());
    Option<String> d = from_param(move p);
    Result<String, int> r = result_ok();
    Option<int> e = early_none();
    int ok = 0;
    if a.is_some() { ok += 1; }
    if b.is_some() { ok += 1; }
    if c.is_some() { ok += 1; }
    if d.is_some() { ok += 1; }
    if r.is_ok() { ok += 1; }
    if e.is_none() { ok += 1; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"ok=%d\n", ok); }
    return 0;
}
