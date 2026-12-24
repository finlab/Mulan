unit delegate_weak_self;

use cstd.stdio;

type Get = delegate () => Option<Counter>;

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

    void install() { cb = lambda [weak this] () => this.upgrade(); }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Get saved = null;
        {
            Counter c = new Counter(7);
            c.install();
            saved = c.cb;
            if live != 1 { puts(c"ctor"); return 1; }
            Option<Counter> up = saved();
            if up.is_none() { puts(c"alive weak lost"); return 2; }
            if up.unwrap().n != 7 { puts(c"call while alive"); return 4; }
        }
        if live != 0 { puts(c"object leaked"); return 3; }
        if saved().is_some() { puts(c"expired weak resurrected"); return 5; }
        puts(c"delegate weak self ok");
    }
    return 0;
}
