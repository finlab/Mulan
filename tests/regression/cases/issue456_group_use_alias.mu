unit issue456_group_use_alias;

use cstd.stdio;
use std.{mem as m, interfaces};

int main() {
    // SAFETY: the test owns the allocation and prints through C stdio.
    unsafe {
        int* p = m.alloc_object<int>();
        p[0] = 7;
        if p[0] != 7 { return 1; }
        m.free_object<int>(p);
        puts(c"group use alias ok");
    }
    return 0;
}
