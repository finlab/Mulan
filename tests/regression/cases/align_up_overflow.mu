unit align_up_overflow;

use cstd.stdio;
use std.mem;

int main() {
    // SAFETY: probe checks align_up overflow behavior.
    unsafe {
        try {
            isize r = align_up(0x7FFFFFFFFFFFFFFF as isize, 2);
            printf(c"r=%lld\n", r as long);
        } catch (ArithmeticException e) {
            puts(c"align_up overflow caught");
        }
        if align_up(0 as isize, 8) != 0 { return 1; }
        if align_up(9 as isize, 8) != 16 { return 2; }
        puts(c"align_up ok");
    }
    return 0;
}
