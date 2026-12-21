unit element_member_call;

use cstd.stdio;
use std.string;
use std.vector;

struct SBox {
    String s;
    SBox(String v) : s(v) {}
    const ref String operator[](isize index) const { return s; }
}

// A member call on a user operator[] result resolves through the ref-returning
// operator (same path as field access), not the builtin array/pointer index rules.
int main() {
    Vector<String> c = ["abcdef"];
    isize l0 = c[0].length();
    isize l1 = (c[0]).length();
    String f = f"[{c[0].left(2)}]";
    SBox b = SBox("xyz");
    isize l2 = b[0].length();
    // SAFETY: probe driver prints through C stdio.
    unsafe {
        printf(c"l0=%lld l1=%lld l2=%lld f=%s\n", l0 as long, l1 as long, l2 as long,
               f.cstr());
    }
    return 0;
}
