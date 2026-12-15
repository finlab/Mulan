unit extras;

use cstd.stdio;

enum Color { Red, Green = 5, Blue }

struct Pair { int a, b; }

int sum_ptr(const int* p, isize n) {
    // SAFETY: the caller passes a live array of at least n ints.
    unsafe {
        int t = 0;
        for i in 0..n { t += p[i]; }
        return t;
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Color c = Color.Green;
        int cv = c as int;
        if cv == 5 { puts(c"enum ok"); }

        int[4] arr = [1, 2, 3, 4];
        if sum_ptr(&arr[0], 4) == 10 { puts(c"array view ok"); }

        if sizeof(int) == 4 and alignof(int) == 4 { puts(c"sizeof ok"); }

        int* p = &arr[0];
        p = p + 1;
        if *p == 2 { puts(c"ptr arith ok"); }

        Pair pr = {1, 2};
        Pair* pp = &pr;
        if pp->b == 2 { puts(c"ptr struct ok"); }

        int x = 0;
        while true {
            x += 1;
            if x == 3 { break; }
        }
        if x == 3 { puts(c"while true ok"); }
    }
    return 0;
}
