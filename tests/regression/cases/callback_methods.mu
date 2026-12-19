unit callback_methods;

use std.option;
use std.result;
use cstd.stdio;

nocopy struct Payload { int v; }

int main() {
    Option<int> some = Option<int>.Some(4);
    Option<int> none = Option<int>.None;
    Option<int> kept = some.filter(lambda (const ref int x) => x % 2 == 0);
    if kept.is_none() { return 1; }
    Option<int> dropped = some.filter(lambda (const ref int x) => x > 10);
    if dropped.is_some() { return 2; }
    if not some.is_some_and(lambda (const ref int x) => x == 4) { return 3; }
    if none.is_some_and(lambda (const ref int x) => true) { return 4; }
    if not none.is_none_or(lambda (const ref int x) => false) { return 5; }
    if some.is_none_or(lambda (const ref int x) => x != 4) { return 6; }

    int seen = 0;
    Option<int> inspected =
        some.inspect(lambda [ref seen] (const ref int x) => { seen = x; });
    if seen != 4 or inspected.is_none() { return 7; }

    Option<Payload> payload = Option<Payload>.Some(Payload(7));
    Option<Payload> filtered =
        (move payload).filter(lambda (const ref Payload p) => p.v > 5);
    int pv = match move filtered {
        Some(p): p.v;
        None: -1;
    };
    if pv != 7 { return 8; }

    Option<Payload> gone = Option<Payload>.Some(Payload(3));
    Option<Payload> empty = (move gone).filter(lambda (const ref Payload p) => p.v > 5);
    if empty.is_some() { return 9; }

    Result<int, int> ok = Result<int, int>.Ok(3);
    Result<int, int> err = Result<int, int>.Err(9);
    if not ok.is_ok_and(lambda (const ref int x) => x == 3) { return 10; }
    if err.is_ok_and(lambda (const ref int x) => true) { return 11; }
    if not err.is_err_and(lambda (const ref int x) => x == 9) { return 12; }
    if ok.is_err_and(lambda (const ref int x) => true) { return 13; }

    int inspected_ok = 0;
    Result<int, int> r1 =
        ok.inspect(lambda [ref inspected_ok] (const ref int x) => { inspected_ok = x; });
    if inspected_ok != 3 or r1.is_err() { return 14; }
    int inspected_err = 0;
    Result<int, int> r2 =
        err.inspect_err(lambda [ref inspected_err] (const ref int x) => { inspected_err = x; });
    if inspected_err != 9 or r2.is_ok() { return 15; }
    if (move r2).unwrap_error() != 9 { return 16; }

    // const views work (copyable receivers are copied by the move receiver).
    const Option<int> copt = Some(6);
    Option<int> ckept = copt.filter(lambda (const ref int x) => x > 5);
    if ckept.is_none() { return 17; }
    const Result<int, int> cres = Ok(6);
    if not cres.is_ok_and(lambda (const ref int x) => x == 6) { return 18; }

    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"callback methods ok"); }
    return 0;
}
