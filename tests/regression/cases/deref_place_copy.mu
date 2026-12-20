unit deref_place_copy;

use cstd.stdio;
use std.string;

extend String {
    bool same_as_self() const { return this == this; }
    String concat_self(String other) const { return this + other; }
}

String make_heap() {
    String s = "0123456789012345678901234";
    return s + "!";
}

String take_copy(String value) { return value; }

String return_deref(const String* q) {
    // SAFETY: the caller passes a pointer to a live String.
    unsafe { return *q; }
}

struct Wrap {
    int len;
    implicit Wrap(const ref String s) { len = s.length() as int; }
}

struct Holder {
    String text;
    int tag;
}

int main() {
    String a = make_heap();
    if not a.same_as_self() { return 1; }
    if a[0] != (48 as byte) or a.length() != 26 { return 2; }
    String b = a.concat_self("x");
    if b.length() != 27 or b != "0123456789012345678901234!x" { return 3; }
    if a[0] != (48 as byte) or a.length() != 26 { return 4; }

    // SAFETY: q points to live locals; the test checks that dereferenced values are copied.
    unsafe {
        String c = make_heap();
        String* q = &c;
        String d = *q;
        if d != c { return 5; }
        d = "short";
        if c[0] != (48 as byte) or c.length() != 26 { return 6; }
        String e = "short";
        e = *q;
        if e != c { return 7; }
        e = "other";
        if c[0] != (48 as byte) or c.length() != 26 { return 8; }
        String t = take_copy(*q);
        if t != c { return 9; }
        t = "taken";
        if c[0] != (48 as byte) or c.length() != 26 { return 10; }
        Holder h = { *q, 3 };
        h.text = "holder";
        if c[0] != (48 as byte) or c.length() != 26 or h.tag != 3 { return 11; }
        String r = return_deref(q);
        if r != c { return 12; }
        r = "ret";
        if c[0] != (48 as byte) or c.length() != 26 { return 13; }
        Wrap w = *q;
        if w.len != 26 or c[0] != (48 as byte) or c.length() != 26 { return 14; }
    }

    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"deref place copy ok"); }
    return 0;
}
