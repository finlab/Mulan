unit delegate_weak_self;

use cstd.stdio;

type Get = delegate () => int;

unsafe int live;

class Counter {
    Get cb;
    int n;

    Counter(int x) {
        n = x;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }

    ~Counter() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }

    void install() { cb = lambda [weak this] () => n; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        {
            Counter c = new Counter(7);
            c.install();
            if live != 1 { puts(c"ctor"); return 1; }
            if c.cb() != 7 { puts(c"call while alive"); return 2; }
        }
        if live != 0 { puts(c"object leaked"); return 3; }
        puts(c"delegate weak self ok");
    }
    return 0;
}