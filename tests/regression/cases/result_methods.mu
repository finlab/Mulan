unit result_methods;

use std.result;
use std.option;
use cstd.stdio;

nocopy struct Payload { int value; }

int main() {
    int calls = 0;

    Result<int, int> some = Ok(3);
    Result<int, int> none = Err(4);

    int a = some.unwrap_or_else(lambda [ref calls] () => {
        calls += 1;
        return 99;
    });
    if a != 3 or calls != 0 { return 1; }
    int b = (move none).unwrap_or_else(lambda [ref calls] () => {
        calls += 1;
        return 99;
    });
    if b != 99 or calls != 1 { return 2; }

    // map keeps the error, map_err transforms it, both accept capturing delegates.
    int bias = 10;
    Result<int, int> mapped =
        Result<int, int>.Ok(5).map(lambda [bias] (int value) => value + bias);
    if not mapped.is_ok() { return 3; }
    if mapped.unwrap() != 15 { return 3; }
    Result<int, int> mapped_bad =
        Result<int, int>.Err(5).map(lambda [bias] (int value) => value + bias);
    if mapped_bad.is_ok() { return 4; }
    if (move mapped_bad).unwrap_error() != 5 { return 4; }
    Result<int, int> mapped_err =
        Result<int, int>.Err(5).map_err(lambda [bias] (int error) => error + bias);
    if mapped_err.is_ok() { return 5; }
    if (move mapped_err).unwrap_error() != 15 { return 5; }
    Result<int, int> mapped_ok_err =
        Result<int, int>.Ok(5).map_err(lambda [bias] (int error) => error + bias);
    if not mapped_ok_err.is_ok() { return 6; }
    if (move mapped_ok_err).unwrap() != 5 { return 6; }

    // and_then / or_else chain Results.
    Result<int, int> chained =
        Result<int, int>.Ok(4).and_then(lambda (int value) => Result<int, int>.Ok(value * 2));
    if chained.unwrap() != 8 { return 7; }
    Result<int, int> skipped =
        Result<int, int>.Err(6).and_then(lambda (int value) => Result<int, int>.Ok(value));
    if skipped.is_ok() { return 8; }
    if (move skipped).unwrap_error() != 6 { return 8; }
    Result<int, int> recovered =
        Result<int, int>.Err(6).or_else(lambda (int error) => Result<int, int>.Ok(error * 2));
    if recovered.unwrap() != 12 { return 9; }
    Result<int, int> kept =
        Result<int, int>.Ok(7).or_else(lambda (int error) => Result<int, int>.Ok(error));
    if kept.unwrap() != 7 { return 10; }

    // ok()/err() bridge Result into Option without copying the active payload.
    Option<int> ok_value = Result<int, int>.Ok(8).ok();
    if ok_value.unwrap() != 8 { return 11; }
    Option<int> ok_error = Result<int, int>.Err(9).ok();
    if ok_error.is_some() { return 12; }
    Option<int> err_value = Result<int, int>.Err(9).err();
    if err_value.unwrap() != 9 { return 13; }
    Option<int> err_ok = Result<int, int>.Ok(8).err();
    if err_ok.is_some() { return 14; }

    // unwrap_error throws on Ok.
    bool threw = false;
    try {
        Result<int, int> good = Ok(1);
        int bad = (move good).unwrap_error();
        calls += bad;
    } catch (InvalidOperationException error) {
        threw = true;
    }
    if not threw { return 15; }

    // Move-only payloads and errors move through map, and_then, ok, and unwrap_error.
    Result<Payload, int> owned = Ok(Payload(11));
    Result<int, int> owned_mapped = (move owned).map(lambda (Payload p) => p.value);
    if owned_mapped.unwrap() != 11 { return 16; }
    Result<int, Payload> owned_err = Err(Payload(12));
    Payload got = (move owned_err).unwrap_error();
    if got.value != 12 { return 17; }
    Result<int, Payload> dropped_err = Err(Payload(13));
    Option<int> dropped = (move dropped_err).ok();
    if dropped.is_some() { return 18; }
    Result<Void, int> unit_ok = Ok(Void());
    if (move unit_ok).ok().is_some() != true { return 19; }
    Result<Void, int> unit_err = Err(14);
    if (move unit_err).unwrap_error() != 14 { return 20; }

    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"result methods ok"); }
    return 0;
}
