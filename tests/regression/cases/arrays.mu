unit arrays;

use cstd.stdio;

void print_int(int v) {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        if v == 0 { putchar(48); return; }
        if v < 0 { putchar(45); v = -v; }
        int[20] digits = {};
        int i = 0;
        while v > 0 { digits[i] = v % 10; v /= 10; i += 1; }
        while i > 0 { i -= 1; putchar(48 + digits[i]); }
    }
}

// A pointer parameter plus the count is the current spelling for an array view.
int sum_n(const int* p, isize n) {
    // SAFETY: the caller passes a live array of at least n ints.
    unsafe {
        int s = 0;
        for i in 0..n { s += p[i]; }
        return s;
    }
}

void set_first(int* p, int v) {
    // SAFETY: the caller passes a live array.
    unsafe { p[0] = v; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        // Aggregate init; omitted elements are zero-filled.
        int[5] a = {1, 2, 3};
        print_int(a[0]); putchar(32);
        print_int(a[2]); putchar(32);
        print_int(a[3]); putchar(32);
        print_int(a[4]); putchar(10);

        // A pointer shares the array's storage.
        int* p = &a[0];
        p[0] = 10;
        print_int(a[0]); putchar(32);
        print_int(p[1]); putchar(32);
        print_int(sizeof(p) as int); putchar(10);
        print_int((sizeof(a) / sizeof(a[0])) as int); putchar(10);

        // Passing the pointer to a callee shares the array.
        print_int(sum_n(&a[0], 5)); putchar(10);
        set_first(&a[0], 7);
        print_int(a[0]); putchar(10);

        // A value binding is a copy: writing it does not affect the array.
        for i in 0..(sizeof(a) / sizeof(a[0])) {
            int v = a[i];
            v = 0;
        }
        print_int(a[1]); putchar(10);

        // Fill element by element, then read.
        int[5] c = {};
        for i in 0..5 {
            c[i] = (i * i) as int;
        }
        int total = 0;
        for i in 0..5 {
            total += c[i];
            c[i] += 10;
        }
        print_int(total); putchar(10);
        for i in 0..5 {
            print_int(c[i]); putchar(32);
        }
        putchar(10);

        auto n = sizeof(a) / sizeof(a[0]);
        if n == 5 { puts(c"len ok"); }
        int s2 = 0;
        for i in 0..(sizeof(a) / sizeof(a[0])) {
            s2 += a[i];
        }
        print_int(s2); putchar(10);
    }
    return 0;
}

