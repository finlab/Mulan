unit array_unwind;

use cstd.stdio;

unsafe int drops;
unsafe int armed;

const class Boom : Exception {
    Boom() { }
}

struct E {
    int v;
    E() { v = 0; }
    E(int x) { v = x; }
    E(const ref E o) {
        // SAFETY: the test deliberately throws while armed for the second element.
        unsafe { if armed != 0 and o.v == 1 { throw new Boom(); } }
        v = o.v;
    }
    E(move E o) { v = o.v; o.v = -1; }
    void operator=(const ref E o) { v = o.v; }
    void operator=(move E o) { v = o.v; o.v = -1; }
    ~E() {
        // SAFETY: the test driver owns the counter.
        unsafe { drops += 1; }
    }
}

struct Holder { E[2] es; }

int main() {
    // SAFETY: the test driver owns the counters and throws its own exceptions.
    unsafe {
        Holder a = {};
        a.es[0] = E(0);
        a.es[1] = E(1);
        int drops_before = drops;
        armed = 1;
        bool caught = false;
        try {
            Holder b = a;
        } catch (Boom e) {
            caught = true;
        }
        armed = 0;
        if not caught { puts(c"expected throw"); return 1; }
        if drops != drops_before + 1 { puts(c"array element cleanup"); return 2; }
        puts(c"array unwind ok");
    }
    return 0;
}
