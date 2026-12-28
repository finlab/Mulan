unit issue441_444_stdlib_bounds;

use cstd.stdio;
use std.string;
use std.vector;

int main() {
    // SAFETY: the test prints through C stdio.
    unsafe {
        Vector<int> v = [1, 2, 3];
        bool returned = v.try_reserve(-1);
        int returned_flag = if returned { 1 } else { 0 };
        printf(c"try_reserve=%d cap=%lld\n", returned_flag, v.capacity() as long);

        String s = "abc";
        bool repeat_threw = false;
        try { String x = s.repeat(-2); } catch (IndexException e) { repeat_threw = true; }
        if not repeat_threw { return 1; }

        String heap = "0123456789abcdefghij";
        heap = move heap;
        if heap.length() != 20 { return 2; }

        StringBuilder sb = StringBuilder();
        sb.append("abc");
        sb = move sb;
        if sb.length() != 3 { return 3; }

        bool cap_threw = false;
        try { StringBuilder b = StringBuilder.with_capacity(-5); }
        catch (InvalidOperationException e) { cap_threw = true; }
        if not cap_threw { return 4; }

        bool reserve_threw = false;
        try { StringBuilder b = StringBuilder(); b.reserve(-1); }
        catch (InvalidOperationException e) { reserve_threw = true; }
        if not reserve_threw { return 5; }

        puts(c"stdlib bounds ok");
    }
    return 0;
}
