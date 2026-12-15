unit generic_issue_regressions;

use cstd.stdio;

T zero<T>() { return T(); }

int sum<T>(T[] a) {
    int n = 0;
    for const ref x in a { n = n + (x as int); }
    return n;
}

interface I {
    ref int get();
}

struct S : I {
    int n;
    S() { n = 0; }
    ref int get() { return n; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int[] a = [ 1, 2, 3 ];
        if sum(a) != 6 { puts(c"for const ref"); return 1; }
        if zero<int>() != 0 { puts(c"zero"); return 2; }
        S s = S();
        s.get() = 4;
        if s.n != 4 { puts(c"ref return"); return 3; }
        puts(c"generic issue regressions ok");
    }
    return 0;
}