unit promote_class_interface;

use cstd.stdio;

interface I {
    int get();
    void set(int x);
    int twice() { return get() * 2; }
}

class C : I {
    int v;
    C(int x) { v = x; }
    int get() { return v; }
    void set(int x) { v = x; }
}

struct WC {
    C c;
    promote c;
}

struct WI {
    dynamic I i;
    promote i;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        C c = new C(5);
        WC wc = { c };
        if wc.get() != 5 { return 1; }
        wc.set(6);
        if c.get() != 6 { return 2; }
        dynamic I i = c;
        WI wi = { i };
        if wi.get() != 6 { return 3; }
        if wi.twice() != 12 { return 4; }
        wi.set(7);
        if c.get() != 7 { return 5; }
        puts(c"promote class interface ok");
    }
    return 0;
}