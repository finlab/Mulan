unit issue625_if_assign_leak;

use cstd.stdio;
use std.string;

unsafe int live = 0;
unsafe int dtors = 0;

class R {
    public int id;
    R(int x) { id = x; // SAFETY: counter.
        unsafe { live += 1; } }
    ~R() { // SAFETY: counter.
        unsafe { live -= 1; dtors += 1; } }
}

class Holder { public R r; }

void rep(String tag) {
    // SAFETY: stdout only.
    unsafe { printf(c"%s live=%d dtors=%d\n", tag.cstr(), live, dtors); fflush(null); }
}

int main() {
    // 1. control: plain assignment.
    {
        R dst = new R(0);
        dst = new R(1);
        rep("1-in");
    }
    rep("1-out");
    // SAFETY: counters.
    unsafe { live = 0; dtors = 0; }

    // 2. if-expression assignment to local handle.
    {
        R dst = new R(2);
        dst = if true { new R(3) } else { new R(4) };
        rep("2-in");
    }
    rep("2-out");
    // SAFETY: counters.
    unsafe { live = 0; dtors = 0; }

    // 3. local declaration from if-expr (control).
    {
        R x = if true { new R(5) } else { new R(6) };
        rep("3-in");
    }
    rep("3-out");
    // SAFETY: counters.
    unsafe { live = 0; dtors = 0; }

    // 4. field assignment from if-expr.
    {
        Holder h = new Holder();
        h.r = new R(7);
        h.r = if true { new R(8) } else { new R(9) };
        rep("4-in");
    }
    rep("4-out");
    // SAFETY: counters.
    unsafe { live = 0; dtors = 0; }

    // 5. field assignment plain (control).
    {
        Holder h = new Holder();
        h.r = new R(10);
        h.r = new R(11);
        rep("5-in");
    }
    rep("5-out");
    // SAFETY: counters.
    unsafe { live = 0; dtors = 0; }

    // 6. static array element.
    {
        R[1] arr = [new R(12)];
        arr[0] = if true { new R(13) } else { new R(14) };
        rep("6-in");
    }
    rep("6-out");
    return 0;
}

