unit generic_capture_lambda;

use cstd.stdio;

type Get = delegate () => int;

int by_value<T>(T v) {
    Get g = lambda [v] () => (v + 93) as int;
    return g();
}

int by_ref<T>(T start) {
    int acc = start as int;
    Get g = lambda [ref acc] () => acc + 1;
    acc = 10;
    return g();
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        printf(c"%d %d %d %d\n", by_value<int>(7), by_value<long>(1), by_ref<int>(0),
               by_ref<long>(0));
    }
    return 0;
}