unit option_niche;

use cstd.stdio;
use std.option;

interface I { int get() const; }
class C : I { int v; C(int x) { v = x; } int get() const { return v; } }

Option<C> get(bool ok) {
    if ok { return Option<C>.Some(new C(3)); }
    return Option<C>.None;
}

Option<C> run(bool ok) {
    C c = get(ok)?;
    return Option<C>.Some(c);
}

int main() {
    if sizeof(Option<C>) as int != sizeof(C) as int { return 1; }
    Option<C> a = Option<C>.Some(new C(5));
    int r = match a {
        Some(c): { c.get() }
        None: { 0 }
    };
    if r != 5 { return 2; }
    Option<C> b = Option<C>.None;
    if not b.is_none() { return 3; }
    Option<dynamic I> d = Option<dynamic I>.Some(new C(4));
    int dr = match d {
        Some(x): { x.get() }
        None: { 0 }
    };
    if dr != 4 { return 4; }
    Option<dynamic I> dn = Option<dynamic I>.None;
    if not dn.is_none() { return 5; }
    Option<C> okv = run(true);
    int v = match okv {
        Some(c): { c.get() }
        None: { -1 }
    };
    if v != 3 { return 6; }
    bool threw = false;
    try {
        C nil = null;
        Option<C> bad = Option<C>.Some(nil);
    } catch (NullReferenceException e) {
        threw = true;
    }
    if not threw { return 7; }
    Option<C> x = Option<C>.Some(new C(7));
    Option<C> y = x;
    x = Option<C>.None;
    if not x.is_none() { return 8; }
    int yv = match y {
        Some(c): { c.get() }
        None: { -1 }
    };
    if yv != 7 { return 9; }
    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"option niche ok"); }
    return 0;
}
