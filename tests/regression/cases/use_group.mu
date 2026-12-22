// use_group — grouped `use std.{a, b};` expands to one import per listed unit, and the
// expanded units participate in text-order directive visibility (including std.comptime).
unit use_group;

use cstd.stdio, std.{mem, interfaces}, std.comptime;

#if target_os == TargetOS.Windows or target_os == TargetOS.Linux or target_os == TargetOS.MacOS {
const bool PLATFORM_KNOWN = true;
}
#else {
const bool PLATFORM_KNOWN = false;
}

struct Slot : IConstIndex<int> {
    int v;
    isize length() const { return 1; }
    int operator[](isize i) const { return v; }
}

int sum<T>(const ref T slot) where T: IConstIndex<int> {
    int total = 0;
    for i in 0..slot.length() {
        total += slot[i];
    }
    return total;
}

int main() {
    isize aligned = mem.align_up(13, 8);
    Slot slot = {7};
    if not PLATFORM_KNOWN or aligned != 16 or sum(slot) != 7 { return 1; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"use group ok"); }
    return 0;
}
