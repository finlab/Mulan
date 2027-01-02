unit issue727_rc_null_handle;
use cstd.stdio;
use std.rc;
int main() {
    Arc<int>[2] a = [Arc<int>(1), Arc<int>(2)];
    for move x in a { int v = x.value(); }
    Arc<int> c = a[0];
    WeakArc<int> w = c.downgrade();
    if w.upgrade().is_some() { return 1; }
    if c.strong_count() != 0 { return 2; }
    if c.weak_count() != 0 { return 3; }
    if w.strong_count() != 0 { return 4; }
    if w.weak_count() != 0 { return 5; }
    try {
        int v = c.value();
        return 6;
    } catch (InvalidOperationException e) { }
    Rc<int>[2] b = [Rc<int>(1), Rc<int>(2)];
    for move x in b { int v = x.value(); }
    Rc<int> d = b[0];
    if d.strong_count() != 0 { return 7; }
    if d.weak_count() != 0 { return 8; }
    Weak<int> wd = d.downgrade();
    if wd.upgrade().is_some() { return 9; }
    if wd.strong_count() != 0 { return 10; }
    if wd.weak_count() != 0 { return 11; }
    // SAFETY: print.
    unsafe { puts(c"issue727 ok"); }
    return 0;
}
