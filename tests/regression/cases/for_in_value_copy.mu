// for_in_value_copy — by-value for-in bindings construct each element through its copy hook
// (containers, struct containers with inline fields, and value cursors).
unit for_in_value_copy;

use cstd.stdio;
use std.option;
use std.string;
use std.vector;

struct Payload {
    String s;
}

struct Box {
    String[2] data;
    isize length() const { return 2; }
    ref String operator[](isize i) { return this.data[i]; }
}

struct StrSource {
    int index;
    Option<String> next() {
        if index >= 2 { return None; }
        index += 1;
        return Some("cursor-payload-0123456789abcdefghijklmnopqrstuvwxyz".repeat(2));
    }
}

struct StrIter {
    byte _;
    StrSource iterator() { StrSource s = { 0 }; return s; }
}

int main() {
    Vector<String> v = Vector<String>();
    for i in 0..3 {
        v.push_back("0123456789abcdefghijklmnopqrstuvwxyz".repeat(3));
    }
    int total = 0;
    for x in v {
        if x.length() == 0 { continue; }
        total += x.length() as int;
    }
    Vector<Payload> pv = Vector<Payload>();
    pv.push_back(Payload(s = "payload-0123456789abcdefghijklmnopqrstuvwxyz".repeat(2)));
    pv.push_back(Payload(s = "second-0123456789abcdefghijklmnopqrstuvwxyz".repeat(2)));
    int plen = 0;
    for p in pv { plen += p.s.length() as int; }
    Vector<Option<String>> ov = Vector<Option<String>>();
    ov.push_back(Some("option-0123456789abcdefghijklmnopqrstuvwxyz".repeat(2)));
    ov.push_back(None);
    int osome = 0;
    for o in ov { if o.is_some() { osome += 1; } }
    Box b = {};
    b.data[0] = "box-0123456789abcdefghijklmnopqrstuvwxyz".repeat(3);
    b.data[1] = "box2-0123456789abcdefghijklmnopqrstuvwxyz".repeat(2);
    int blen = 0;
    for x in b { blen += x.length() as int; }
    StrIter it = {};
    int clen = 0;
    for s in it { clen += s.length() as int; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"%d %d %d %d %d\n", total, plen, osome, blen, clen); }
    return 0;
}
