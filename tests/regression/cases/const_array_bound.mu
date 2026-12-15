// const_array_bound.mu — a compile-time constant is a valid array length: a unit-level `const`, an
// arithmetic form of it, a target constant, and a `sizeof`-derived constant.
unit const_array_bound;

use std.comptime;
use cstd.stdio;

const isize SIZE = 16;
const isize WIDE = SIZE * 2;

struct P { int x; int y; }

const isize N_P = sizeof(P);

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int[SIZE] a = [];
        int[WIDE] b = [];
        int[target_pointer_bits / 16] c = [];
        int[N_P] g = [];
        g[0] = 1;

        if sizeof(a) != SIZE * sizeof(int) { puts(c"const bound failed"); return 1; }
        if sizeof(b) != WIDE * sizeof(int) { puts(c"arithmetic bound failed"); return 2; }
        if sizeof(c) != (target_pointer_bits / 16) * sizeof(int) {
            puts(c"comptime bound failed");
            return 3;
        }
        if sizeof(g) != N_P * sizeof(int) { puts(c"sizeof bound failed"); return 4; }
        puts(c"const array bound ok");
    }
    return 0;
}
