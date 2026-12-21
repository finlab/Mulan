unit promote_generic;

use cstd.stdio;

interface I {
    int get();
}

class C : I {
    int v;
    C(int x) { v = x; }
    int get() { return v; }
}

struct Inner {
    int v;
    int get() const { return v; }
    void set(int x) { v = x; }
}

struct Box<T> {
    T value;
    promote value;
}

struct WG<T> where T: I {
    T t;
    promote t;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Inner inner = {};
        inner.v = 5;
        Box<Inner> b = { inner };
        if b.get() != 5 { return 1; }
        b.set(6);
        if b.value.v != 6 { return 2; }
        Box<int> bi = { 3 };
        if bi.value != 3 { return 3; }

        C c = new C(7);
        WG<C> wg = { c };
        if wg.get() != 7 { return 4; }
        puts(c"promote generic ok");
    }
    return 0;
}