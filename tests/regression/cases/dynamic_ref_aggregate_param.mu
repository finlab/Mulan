unit dynamic_ref_aggregate_param;

use cstd.stdio;

// A dynamic call passes a `ref` aggregate argument as a borrow: the implementation
// observes the caller's value, and the call must not add an extra strong reference
// that outlives the value.

class Target {
    int v;
    Target(int x) { v = x; }
}

struct Box {
    Target t;
}

class Probe {
    weak Target t;
    Probe() { t = null; }
    bool has() {
        match t.upgrade() {
            Some(_): { return true; }
            None: { return false; }
        }
    }
}

interface Observer {
    int peek(ref Box b);
}

class Impl : Observer {
    int peek(ref Box b) { return b.t.v; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Probe probe = new Probe();
        {
            Target t = new Target(5);
            probe.t = t;
            Box box = Box(t);
            t = null;
            dynamic Observer o = new Impl();
            if o.peek(box) != 5 { puts(c"peek failed"); return 1; }
        }
        if probe.has() { puts(c"ref argument leaked"); return 1; }
        puts(c"dynamic ref aggregate param ok");
    }
    return 0;
}
