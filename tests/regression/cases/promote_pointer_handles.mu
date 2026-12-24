unit promote_pointer_handles;

use cstd.stdio;

interface I {
    int get();
}

class C : I {
    int v;
    C(int x) { v = x; }
    int get() { return v; }
    void set(int x) { v = x; }
}

struct WC {
    C* p;
    /// # Safety
    /// p points to a live class handle for the duration of every promoted access.
    unsafe promote all *p;
}

struct WI {
    dynamic I* p;
    /// # Safety
    /// p points to a live interface value for the duration of every promoted access.
    unsafe promote *p;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio and owns its locals.
    unsafe {
        C c = new C(5);
        WC wc = { &c };
        if wc.get() != 5 { return 1; }
        wc.set(6);
        if c.v != 6 { return 2; }
        if wc.v != 6 { return 3; }
        wc.v = 7;
        if c.v != 7 { return 4; }

        dynamic I i = c;
        dynamic I* pi = &i;
        WI wi = { pi };
        if wi.get() != 7 { return 5; }

        WC null_wc = {};
        try {
            int value = null_wc.get();
            if value >= 0 { return 6; }
        } catch (NullReferenceException e) {
        }
        WI null_wi = {};
        try {
            int value = null_wi.get();
            if value >= 0 { return 7; }
        } catch (NullReferenceException e) {
        }
        puts(c"promote pointer handles ok");
    }
    return 0;
}