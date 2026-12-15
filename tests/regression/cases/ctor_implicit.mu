unit ctor_implicit;

use cstd.stdio;

unsafe int ctors;

struct S {
    int x;
    S() {
        x = 5;
        // SAFETY: test counter.
        unsafe { ctors += 1; }
    }
}

struct O {
    S s;
    int y;
}

struct Twice {
    S a;
    S b;
}

class NoCtor {
    public S s;
}

class WithCtor {
    public S s;
    WithCtor() { }
}

int main() {
    // SAFETY: the test uses stdout and its own counter.
    unsafe {
        // A declaration with no initializer uses the implicit default constructor.
        Twice t = Twice();
        if t.a.x != 5 { puts(c"twice a"); return 1; }
        if t.b.x != 5 { puts(c"twice b"); return 2; }

        // Aggregate initialization: a provided field is copied, omitted fields are
        // default-constructed.
        O o = { S(), 7 };
        if o.s.x != 5 or o.y != 7 { puts(c"aggregate"); return 3; }

        O z = {};
        if z.s.x != 5 or z.y != 0 { puts(c"empty braces"); return 4; }

        // A class with no user constructor synthesizes one that constructs its members.
        NoCtor nc = new NoCtor();
        if nc.s.x != 5 { puts(c"class without ctor"); return 5; }

        // A user constructor that does not mention the member still default-constructs it.
        WithCtor wc = new WithCtor();
        if wc.s.x != 5 { puts(c"class ctor member"); return 6; }

        printf(c"ctors=%d\n", ctors);
    }
    return 0;
}
