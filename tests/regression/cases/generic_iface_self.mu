unit generic_iface_self;

use cstd.stdio;

interface I<T> {
    T get();
    Self make();
}

class C<T> : I<T> {
    T v;
    C() { }
    T get() { return v; }
    C<T> make() {
        C<T> x = new C<T>();
        x.v = v;
        return x;
    }
}

struct S<T> : I<T> {
    T v;
    S() { }
    T get() { return v; }
    S<T> make() {
        S<T> x = S<T>();
        x.v = v;
        return x;
    }
}

interface P {
    int get();
    Self make();
}

class PC : P {
    int v;
    PC() { }
    int get() { return v; }
    PC make() {
        PC x = new PC();
        x.v = v;
        return x;
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        C<int> c = new C<int>();
        c.v = 4;
        C<int> cm = c.make();
        if cm.get() != 4 { puts(c"class"); return 1; }

        S<int> s = S<int>();
        s.v = 5;
        S<int> sm = s.make();
        if sm.get() != 5 { puts(c"struct"); return 2; }

        PC p = new PC();
        p.v = 6;
        PC pm = p.make();
        if pm.get() != 6 { puts(c"plain class"); return 3; }

        puts(c"generic iface self ok");
    }
    return 0;
}