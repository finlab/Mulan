unit issue496_497_nothrow_mem;

use cstd.stdio;
use std.mem;
use std.string;

int main() {
    // SAFETY: the test uses its own buffers and C stdio.
    unsafe {
        String a = "abc".repeat(20);
        String b = take(move a);
        if b.length() != 60 { return 1; }
        StringBuilder sb = StringBuilder();
        sb.append("xy");
        StringBuilder copy = sb;
        copy.append("z");
        if sb.to_string() != "xy" or copy.to_string() != "xyz" { return 2; }
        int[] empty = [];
        int[] also_empty = [];
        fill(empty, 1);
        copy(also_empty, empty);
        puts(c"nothrow mem ok");
    }
    return 0;
}
