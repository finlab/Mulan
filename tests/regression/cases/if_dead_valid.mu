// Valid dead arms pass the syntax check; #error inside a dead arm must not trigger.
unit if_dead_valid;

use std.comptime;
use cstd.stdio;

enum E {
#if target_os == TargetOS.Windows and target_os == TargetOS.Linux {
    A,
}
#else {
    B,
}
}

struct S {
#if target_os == TargetOS.Windows and target_os == TargetOS.Linux {
    int x;
}
#else {
    int y;
}
}

int main() {
    // SAFETY: the test only writes to stdout through C stdio.
    unsafe {
#if target_os == TargetOS.Windows and target_os == TargetOS.Linux {
#error "must not trigger"
}
        S s = { 3 };
        int v =
#if target_os == TargetOS.Windows and target_os == TargetOS.Linux {
            1
}
#else {
            2
};
        if s.y != 3 or v != 2 or (E.B as int) != 0 {
            puts(c"dead arm bad");
            return 1;
        }
        puts(c"dead arm ok");
    }
    return 0;
}
