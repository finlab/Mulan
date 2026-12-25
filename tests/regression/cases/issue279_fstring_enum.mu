unit issue279_fstring_enum;

use cstd.stdio;
use std.string;

enum E { A, B }

int main() {
    E e = E.B;
    String a = f"{e}";
    String b = f"{(e as int):x}";
    // SAFETY: prints formatted strings.
    unsafe { printf(c"[%s] [%s]\n", a.cstr(), b.cstr()); }
    return 0;
}
