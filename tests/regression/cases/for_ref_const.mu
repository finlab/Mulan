// for_ref_const.mu — read-only iteration over a const sequence (and over a mutable one)
unit for_ref_const;

use cstd.stdio;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int[] base = [1, 2, 3];
        const int[] rs = base;
        int sum = 0;
        for const ref v in rs { sum += v; }
        if sum != 6 { puts(c"const slice iteration failed"); return 1; }

        int sum2 = 0;
        for const ref v in base { sum2 += v; }
        if sum2 != 6 { puts(c"mutable slice read-only iteration failed"); return 2; }

        puts(c"for const ref ok");
    }
    return 0;
}
