unit ptr;

use cstd.stdio;
use std.mem;

struct Point {
    int x, y;
}

void print_int(int v) {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        if v == 0 {
            putchar(48);
            return;
        }
        if v < 0 {
            putchar(45);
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
            putchar(48 + digits[i]);
        }
    }
}

// Writes to the caller's variable through a pointer.
void add_to(int* p, int d) {
    // SAFETY: the caller passes a live, aligned int pointer.
    unsafe { *p += d; }
}

void exchange_ptrs(int* a, int* b) {
    // SAFETY: the caller passes two live, aligned int pointers to distinct objects.
    unsafe {
        int t = *a;
        *a = *b;
        *b = t;
    }
}

// Read-only pointer parameter.
int sum_readonly(const int* p, int n) {
    // SAFETY: the caller passes a live array of at least n ints.
    unsafe {
        int s = 0;
        for i in 0..n {
            s += p[i];
        }
        return s;
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int x = 10;
        int y = 20;
        int* px = &x;
        print_int(*px); putchar(10);
        *px = 15;
        print_int(x); putchar(10);
        *px += 5;
        print_int(x); putchar(10);

        add_to(&x, 7);
        print_int(x); putchar(10);
        exchange_ptrs(&x, &y);
        print_int(x); putchar(32);
        print_int(y); putchar(10);

        int[4] arr = [5, 6, 7, 8];
        int* p = &arr[0];
        print_int(p[2]); putchar(10);
        print_int(*(p + 3)); putchar(10);
        p[0] += 1;
        print_int(arr[0]); putchar(10);

        print_int(sum_readonly(&arr[0], 4)); putchar(10);

        int* buf = mu_alloc(4 * sizeof(int) as usize) as int*;
        if buf == null {
            puts(c"alloc failed");
            return 1;
        }
        for i in 0..4 {
            buf[i] = i * 3;
        }
        print_int(buf[3]); putchar(10);
        print_int(sum_readonly(buf, 4)); putchar(10);
        mu_free(buf as void*);

        int* empty = null;
        if empty == null {
            puts(c"null ok");
        }

        Point pt = {1, 2};
        Point* pp = &pt;
        pp->x = 42;
        print_int(pt.x); putchar(10);
        auto via_ptr = pp->y + 1;
        print_int(via_ptr); putchar(10);
    }
    return 0;
}
