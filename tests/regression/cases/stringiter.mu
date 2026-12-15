unit stringiter;

use cstd.stdio;

struct P { int x, y; }

P mk(int a, int b) {
    return P(a, b);
}

void show(String s) {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        for i in 0..s.length() {
            putchar(s.at(i) as int);
        }
        putchar(10);
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        show("hi");

        int[] e = [];
        int n = 0;
        for v in e { n += 1; }
        if e.length() == 0 and n == 0 { puts(c"empty slice ok"); }

        P z = P();
        if z.x == 0 and z.y == 0 { puts(c"ctor zero ok"); }

        P a = mk(5, 6);
        P b = a;
        b.x = 9;
        if a.x == 5 and b.x == 9 { puts(c"return value ok"); }

        String g = "global";
        String h = g;
        if h.length() == 6 and h.at(0) == 103 as byte { puts(c"const string ok"); }

        uint u = 0xFFFFFFFFu;
        if u == 4294967295u { puts(c"uint literal ok"); }

        long big = 1;
        for i in 0..40 { big *= 2; }
        if big == 1099511627776 { puts(c"long ok"); }
    }
    return 0;
}


