unit str_struct;

use cstd.stdio;
use std.string;

struct Box {
    String s;
    int tag;
}

class Holder {
    String name;
    Holder() { name = ""; }
    ~Holder() { }
}

Box mk() {
    Box b = {"made", 7};
    return b;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        // Literal / length / indexing / byte iteration / value comparison.
        String s = "abc";
        if s.length() != 3 { return 1; }
        if s.at(0) != (97 as byte) or s.at(2) != (99 as byte) { return 2; }
        if s != "abc" { return 3; }
        if s == "abd" { return 4; }
        String lit = "abc";
        if lit.length() != 3 or lit.at(1) != (98 as byte) { return 5; }
        int n = 0;
        isize i = 0;
        while i < s.length() {
            n += 1;
            i = i + 1;
        }
        if n != 3 { return 6; }
        String xyz = "xyz";
        i = 0;
        while i < xyz.length() {
            n += 1;
            i = i + 1;
        }
        if n != 6 { return 7; }

        // Zero value / methods.
        String z = String();
        if z.length() != 0 { return 8; }
        if s.at(1) != (98 as byte) { return 12; }

        // Concatenation / c_str.
        String t = s.concat("de");
        if t != "abcde" { return 13; }
        if t.at(4) != (101 as byte) { return 14; }
        char* p = t.cstr();
        if p[5] != 0 { return 15; }
        String u = s + "xyz";
        if u.length() != 6 or u != "abcxyz" { return 16; }

        // Struct field / copy / return / class field.
        Box b = {"box", 1};
        if b.s != "box" { return 20; }
        Box b2 = b;
        if b2.s != "box" or b2.tag != 1 { return 21; }
        Box m = mk();
        if m.s != "made" or m.tag != 7 { return 22; }
        Holder h = new Holder();
        h.name = "held";
        if h.name != "held" { return 23; }
        h = null;
        char[8] buf = [];
        buf[0] = 'a';
        buf[1] = 'b';
        buf[2] = 'c';
        if buf[2] != 'c' or buf[3] != 0 { return 25; }

        puts(c"str struct ok");
    }
    return 0;
}
