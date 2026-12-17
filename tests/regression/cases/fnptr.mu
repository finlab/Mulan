unit fnptr;

use cstd.stdio;

extern void qsort(void* base, usize n, usize size, unsafe (const void*, const void*) => int cmp);

type Op = (int, int) => int;

int add(int a, int b) { return a + b; }
int mul(int a, int b) { return a * b; }

const Op TABLE_ADD = add;
const Op TABLE_MUL = mul;

struct Cell {
    Op op;
    int seed;
}

int apply(Op f, int a, int b) { return f(a, b); }

int ascending(const void* a, const void* b) {
    // SAFETY: qsort passes valid pointers to the compare callback.
    unsafe { return *(a as const int*) - *(b as const int*); }
}

void print_int(int v) {
    // SAFETY: the test driver writes to stdout through C stdio.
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
        Op f = add;
        print_int(f(3, 4)); putchar('\n');
        f = mul;
        print_int(f(3, 4)); putchar('\n');
        print_int(apply(add, 10, 5)); putchar('\n');

        Op g = null;
        if g == null { puts(c"null"); }
        g = add;
        if g != null { puts(c"set"); }
        if g == add { puts(c"eq"); }
        if g == mul { puts(c"bad"); } else { puts(c"ne"); }

        print_int(sizeof(Op) as int); putchar('\n');

        Cell c = { mul, 6 };
        print_int(c.op(c.seed, 7)); putchar('\n');

        Op[] ops = [ add, mul ];
        print_int(ops[0](1, 2) + ops[1](3, 4)); putchar('\n');

        int[] xs = [5, 3, 9, 1, 4];
        qsort((&xs[0]) as void*, xs.length() as usize, sizeof(int) as usize,
              ascending as unsafe (const void*, const void*) => int);
        print_int(xs[0]); putchar(' '); print_int(xs[4]); putchar('\n');

        int[] ys = [2, 8, 6];
        qsort((&ys[0]) as void*, ys.length() as usize, sizeof(int) as usize,
              (lambda (const void* a, const void* b) => *(b as const int*) - *(a as const int*))
                  as unsafe (const void*, const void*) => int);
        print_int(ys[0]); putchar(' '); print_int(ys[2]); putchar('\n');

        print_int(TABLE_ADD(2, 3) + TABLE_MUL(2, 3)); putchar('\n');

        auto out = putchar;
        out('!'); out('\n');
    }
    return 0;
}