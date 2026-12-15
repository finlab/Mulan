// enum_cmp.mu — enums compare only with the same enum; to/from ints needs explicit `as`
unit enum_cmp;

use cstd.stdio;

enum Level { Low, Mid = 5, High }

void print_int(int v) {
    // SAFETY: writes to stdout only; no pointer or memory access.
    unsafe {
        if v == 0 {
            putchar('0');
            return;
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
        Level a = Level.Low;
        Level b = Level.Mid;
        Level c = Level.High;

        if a == Level.Low and a != b { puts(c"eq ok"); }
        if Level.Low < b and a <= Level.Mid and b <= b { puts(c"lt ok"); }
        if c > b and c >= b and b >= b { puts(c"gt ok"); }
        if not (c < b) and not (a > b) { puts(c"not ok"); }

        // order = underlying integer value (Mid = 5), not declaration order
        int bi = b as int;
        print_int(bi);
        putchar('\n');
        Level back = 6 as Level;
        if back == Level.High { puts(c"roundtrip ok"); }

        // arithmetic allowed after explicit conversion out
        int hi = (c as int) + 1;
        print_int(hi);
        putchar('\n');
    }
    return 0;
}
