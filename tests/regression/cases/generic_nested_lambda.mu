unit generic_nested_lambda;

use cstd.stdio;

T applyA<T>(delegate () => T f) { return f(); }
T applyB<T>(delegate () => T f) { return f(); }
T id2<T>(T x) { return x; }

// A lambda argument to a generic call nested inside another generic call must compile
// (inference carries through the inner call's return type without an HIR type mismatch).
int main() {
    int a = applyA(lambda () => applyA(lambda () => 1));
    int b = applyA(lambda () => applyB(lambda () => 2));
    int c = id2(applyA(lambda () => 3));
    int d = applyA(lambda () => applyB(lambda () => applyA(lambda () => 4)));
    int e = 0;
    e = applyA(lambda () => applyB(lambda () => 5));
    // SAFETY: probe driver prints through C stdio.
    unsafe { printf(c"a=%d b=%d c=%d d=%d e=%d\n", a, b, c, d, e); }
    return 0;
}
