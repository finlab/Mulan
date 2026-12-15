unit discard_expr_cleanup;

use cstd.stdio;

unsafe int live;
unsafe int env_live;

class Box {
    int id;
    Box(int x) {
        id = x;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }
    ~Box() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }
}

Option<Box> make_opt() { return Some(new Box(1)); }

class Env {
    int tag;
    Env(int t) {
        tag = t;
        // SAFETY: the test driver owns this counter.
        unsafe { env_live += 1; }
    }
    ~Env() {
        // SAFETY: the test driver owns this counter.
        unsafe { env_live -= 1; }
    }
}

type Get = delegate () => int;

Get make_cb() {
    Env e = new Env(7);
    Get d = lambda [e] () => e.tag;
    return d;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        make_opt();
        if live != 0 { puts(c"variant discarded"); return 1; }
        make_cb();
        if env_live != 0 { puts(c"delegate discarded"); return 2; }
        puts(c"discard expr cleanup ok");
    }
    return 0;
}