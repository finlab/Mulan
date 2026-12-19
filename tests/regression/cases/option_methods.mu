unit option_methods;

use std.option;
use std.result;
use cstd.stdio;

nocopy struct Payload { int value; }

int plus_one(int value) { return value + 1; }

int main() {
    int calls = 0;

    // unwrap_or_else does not evaluate the fallback for Some.
    Option<int> some = Some(3);
    int a = some.unwrap_or_else(lambda [ref calls] () => {
        calls += 1;
        return 99;
    });
    if a != 3 or calls != 0 { return 1; }
    Option<int> none = None;
    int b = none.unwrap_or_else(lambda [ref calls] () => {
        calls += 1;
        return 99;
    });
    if b != 99 or calls != 1 { return 2; }

    // map accepts named functions, non-capturing lambdas, and capturing delegates,
    // including a cached method instance reused with a different callable kind.
    Option<int> mapped_fn = some.map(plus_one);
    if mapped_fn.unwrap() != 4 { return 3; }
    int bias = 10;
    Option<int> mapped_cap = some.map(lambda [bias] (int value) => value + bias);
    if mapped_cap.unwrap() != 13 { return 4; }
    Option<int> empty_mapped = none.map(lambda [bias] (int value) => value + bias);
    if empty_mapped.is_some() { return 5; }

    // and_then / or_else chain Options; None skips and_then.
    Option<int> chained = Option<int>.Some(4).and_then(lambda (int value) => Option<int>.Some(value * 2));
    if chained.unwrap() != 8 { return 6; }
    Option<int> missing = None;
    Option<int> skipped = missing.and_then(lambda (int value) => Option<int>.Some(value * 2));
    if skipped.is_some() { return 7; }
    Option<int> fallback = none.or_else(lambda [bias] () => Option<int>.Some(bias));
    if fallback.unwrap() != 10 { return 8; }
    Option<int> kept = some.or_else(lambda () => Option<int>.Some(0));
    if kept.unwrap() != 3 { return 9; }

    // Move-only payloads flow through and_then and or_else without copying.
    Option<Payload> payload = Some(Payload(7));
    Option<int> moved = (move payload).and_then(lambda (Payload p) => Option<int>.Some(p.value));
    if moved.unwrap() != 7 { return 10; }
    Option<Payload> kept_payload = Option<Payload>.Some(Payload(8));
    Option<Payload> still_there = (move kept_payload).or_else(lambda () => Option<Payload>.None);
    int kept_value = match move still_there {
        Some(p): p.value;
        None: -1;
    };
    if kept_value != 8 { return 11; }

    // ok_or / ok_or_else bridge Option into Result; the lazy error is not built for Some.
    int error_calls = 0;
    Result<int, int> ok = some.ok_or(5);
    if not ok.is_ok() { return 12; }
    if (move ok).unwrap() != 3 { return 12; }
    Result<int, int> err = none.ok_or(5);
    if err.is_ok() { return 13; }
    if (move err).unwrap_error() != 5 { return 13; }
    Result<int, int> lazy_ok = some.ok_or_else(lambda [ref error_calls] () => {
        error_calls += 1;
        return 5;
    });
    if not lazy_ok.is_ok() { return 14; }
    if error_calls != 0 { return 14; }
    Result<int, int> lazy_err = none.ok_or_else(lambda [ref error_calls] () => {
        error_calls += 1;
        return 5;
    });
    if lazy_err.is_ok() { return 15; }
    if error_calls != 1 { return 15; }
    if (move lazy_err).unwrap_error() != 5 { return 16; }

    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"option methods ok"); }
    return 0;
}
