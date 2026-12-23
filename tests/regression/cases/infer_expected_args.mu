// infer_expected_args — expected-driven generic arguments: lambda parameters from the
// delegate signature, an empty array literal bound by the expected result type, and a
// bare `None` matched once another argument binds the type parameter.
unit infer_expected_args;

use cstd.stdio;
use std.option;

int apply(delegate (int) => int f) { return f(1); }
int apply(int x) { return 99; }

T[] echo<T>(T[] seed) { return seed; }

Option<T> wrap<T>(Option<T> a, T b) { return Some(b); }

int main() {
    if apply(lambda (int x) => x + 1) != 2 { return 1; }
    if apply(5) != 99 { return 2; }

    int[] a = echo([]);
    if a.length() != 0 { return 3; }

    Option<int> w = wrap(None, 4);
    if w.is_none() or w.unwrap() != 4 { return 4; }

    // SAFETY: the regression driver writes to stdout through C stdio.
    unsafe { puts(c"infer expected args ok"); }
    return 0;
}
