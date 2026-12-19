unit const_step3_fixes;
use std.option;
use std.result;
use std.mem;
use std.string;
use cstd.stdio;

class C {
public:
    int v;
    C(int x) { v = x; }
    int get() const { return v; }
    int probe() const { return get(); }
    int demo() { return get(); }
}

interface I { int f() const; }
class K : I {
public:
    int v;
    K(int x) { v = x; }
    int f() const { return v; }
}

variant W { A int; B; }

int read_const_ref(const ref W w) {
    return match w { W.A(const ref x): x; W.B: 0; };
}

int read_const_ptr(const int* p) {
    // SAFETY: caller passes a live scalar address.
    unsafe { return p[0]; }
}

int main() {
    C c = new C(6);
    if c.demo() != 6 { return 1; }

    const C cc = new C(5);
    if not (cc is C) { return 2; }
    int matched = match cc { C obj: obj.v; null: -1; };
    if matched != 5 { return 3; }

    const dynamic I ci = new K(7);
    if not (ci is K) { return 4; }
    int dyn = match ci { K obj: obj.v; null: 0; else: -1; };
    if dyn != 7 { return 5; }

    const W w = W.A(8);
    if read_const_ref(w) != 8 { return 6; }

    const Option<C> oc = Some(new C(4));
    const C held = oc.unwrap();
    if held.get() != 4 { return 7; }

    const Option<int> oi = Some(3);
    if oi.unwrap() != 3 { return 8; }

    Option<const int> co = Some(4);
    if co.unwrap() != 4 { return 9; }
    if co.unwrap_or(9) != 4 { return 10; }
    Option<int> mapped = co.map(lambda (int v) => v + 1);
    if mapped.unwrap() != 5 { return 11; }

    Result<const int, int> ro = Ok(2);
    if ro.unwrap() != 2 { return 12; }
    Result<const int, int> re = Err(5);
    if re.unwrap_or(9) != 9 { return 13; }

    int[] dst = [0, 0];
    const int[] src = [1, 2];
    copy<int>(dst, src);
    if dst[0] != 1 or dst[1] != 2 { return 14; }
    int scalar = 1;
    const int* cp = &scalar;
    if read_const_ptr(cp) != 1 { return 15; }

    const byte[] raw = [65 as byte];
    if String.from_bytes(raw).unwrap().length() != 1 { return 16; }

    // SAFETY: test writes fixed text through C stdio.
    unsafe { puts(c"const step3 ok"); }
    return 0;
}
