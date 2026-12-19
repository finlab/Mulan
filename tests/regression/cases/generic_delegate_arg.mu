unit generic_delegate_arg;

use cstd.stdio;

int call<T>(delegate (T) => int f, T x) {
    return f(x);
}

int inc(int x) { return x + 1; }

int main() {
    if call(inc, 3) != 4 { return 1; }
    if call(lambda (int x) => x * 2, 4) != 8 { return 2; }
    int bias = 5;
    if call(lambda [bias] (int x) => x + bias, 2) != 7 { return 3; }
    if call(inc, 5) != 6 { return 4; }
    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"generic delegate arg ok"); }
    return 0;
}
