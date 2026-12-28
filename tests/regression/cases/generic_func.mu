unit generic_func;

use cstd.stdio;

T max<T>(T a, T b) { return if a > b { a } else { b }; }

T twice<T>(T x) {
    T r = x + x;
    return r;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int a = max<int>(3, 7);
        long b = max<long>(10, 4);
        int c = twice<int>(21);

        if a == 7 and b == 10 and c == 42 { puts(c"generic func ok"); }
    }
    return 0;
}