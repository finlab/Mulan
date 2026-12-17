unit issue278_fstring_neg_hex;

use cstd.stdio;
use std.string;

int main() {
    int i = -42;
    short s = -1;
    byte b = 255;
    long l = -1;
    String a = f"{i:x}";
    String c = f"{i:08x}";
    String d = f"{s:x}";
    String e = f"{b:x}";
    String f2 = f"{l:x}";
    String g = f"{i}";
    // SAFETY: prints formatted strings.
    unsafe {
        printf(c"[%s] [%s] [%s] [%s] [%s] [%s]\n", a.cstr(), c.cstr(), d.cstr(),
               e.cstr(), f2.cstr(), g.cstr());
    }
    return 0;
}