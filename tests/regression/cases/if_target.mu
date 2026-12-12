unit if_target;

use std.comptime;
use cstd.stdio;

// Target constants are ordinary values: the matches are checked for coverage.
int classify() {
    match target_os {
        TargetOS.Windows: { return 1; }
        TargetOS.Linux: { return 2; }
        TargetOS.MacOS: { return 3; }
    }
}

isize addr_bits() {
    match target_arch {
        TargetArch.X86_64: { return 64; }
        TargetArch.AArch64: { return 64; }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        if classify() < 1 or classify() > 3 {
            return 1;
        }
        if addr_bits() != target_pointer_bits {
            return 2;
        }
        if target_endianness == Endianness.Little and target_pointer_bits != 64 {
            return 3;
        }
        putchar('o');
        putchar('k');
        putchar('\n');
    }
    return 0;
}
