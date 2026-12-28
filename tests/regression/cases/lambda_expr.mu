unit lambda_expr;

use cstd.stdio;

extern void qsort(void* base, usize n, usize size,
                  unsafe (const void*, const void*) => int cmp);

type Op = (int, int) => int;
type Pred = (int) => bool;
type Show = (int) => void;

int apply(Op f, int a, int b) { return f(a, b); }

int twice(int x) { return x * 2; }

void print_int(int v) {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        if v == 0 {
            putchar('0');
            return;
        }
        if v < 0 {
            putchar('-');
            v = -v;
        }
        int[20] digits = [];
        int i = 0;
        while v > 0 {
            digits[i] = v % 10;
            v /= 10;
            i += 1;
        }
        while i > 0 {
            i -= 1;
            putchar('0' + digits[i]);
        }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        auto sq = lambda (int x) => x * x;
        print_int(sq(7));
        putchar(10);

        auto clamp = lambda (int x) => {
            if (x < 0) { return 0; }
            if (x > 100) { return 100; }
            return x;
        };
        print_int(clamp(-5));
        putchar(' ');
        print_int(clamp(50));
        putchar(' ');
        print_int(clamp(500));
        putchar(10);

        Show show = lambda (int v) => {
            putchar('[');
            print_int(v);
            putchar(']');
        };
        show(42);
        putchar(10);

        print_int(apply(lambda (int a, int b) => a * 10 + b, 3, 4));
        putchar(10);

        Pred is_even = lambda (int x) => x % 2 == 0;
        if (is_even(8)) { puts(c"even"); }

        auto pick = lambda (int a, int b) => {
            return if a > b { a } else { b };
        };
        print_int(pick(3, 9));
        putchar(10);

        Op acc = lambda (int a, int b) => a + b;
        Op acc2 = acc;
        if (acc == acc2) { puts(c"same"); }

        Op[] ops = [lambda (int a, int b) => a - b, lambda (int a, int b) => b - a];
        print_int(ops[0](9, 4));
        putchar(' ');
        print_int(ops[1](9, 4));
        putchar(10);

        int[] ys = [8, 2, 6];
        qsort((&ys[0]) as void*, ys.length() as usize, sizeof(int) as usize,
              (lambda (const void* a, const void* b) => *(a as const int*) - *(b as const int*)) as unsafe (const void*, const void*) => int);
        print_int(ys[0]);
        putchar(' ');
        print_int(ys[1]);
        putchar(' ');
        print_int(ys[2]);
        putchar(10);

        auto t = lambda (int x) => twice(x) + 1;
        print_int(t(5));
        putchar(10);
    }
    return 0;
}