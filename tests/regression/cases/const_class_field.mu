unit const_class_field;

use cstd.stdio;

unsafe int destroyed;

class C {
public:
    int v;
    C(int x) { v = x; }
    // SAFETY: the test driver is single-threaded and owns the global counter.
    ~C() { unsafe { destroyed += 1; } }
}

struct Holder {
public:
    const C c;
    Holder(C x) : c(x) { }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio and checks the global.
    unsafe {
        {
            C c = new C(7);
            Holder h = Holder(c);
            if h.c.v != 7 { puts(c"const class field read failed"); return 1; }
        }
        if destroyed != 1 { puts(c"const class field release failed"); return 2; }
        puts(c"const class field ok");
    }
    return 0;
}
