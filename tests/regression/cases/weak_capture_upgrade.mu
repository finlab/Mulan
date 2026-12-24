unit weak_capture_upgrade;

use cstd.stdio;

class C {
    public int v;
    C(int x) { v = x; }
}

delegate () => Option<C> make_weak() {
    C g = new C(5);
    return lambda [weak g] () => g.upgrade();
}

int main() {
    C c = new C(7);
    auto live_fn = lambda [weak c] () => c.upgrade();
    Option<C> live = live_fn();
    if live.is_none() { return 1; }
    C up = live.unwrap();
    if up.v != 7 { return 2; }

    auto expired_fn = make_weak();
    if expired_fn().is_some() { return 3; }
    if expired_fn().is_some() { return 4; }
    // SAFETY: test driver writes to stdout through C stdio.
    unsafe { puts(c"weak capture upgrade ok"); }
    return 0;
}
