unit ctor_member_init;

use cstd.stdio;

unsafe int made;
unsafe int destroyed;

const class Boom : Exception {
    Boom() { }
}

nocopy struct E {
    int id;
    E(int n) {
        // SAFETY: test counter.
        unsafe { made += 1; }
        id = n;
        if n == 2 {
            // SAFETY: the test deliberately throws.
            unsafe { throw new Boom(); }
        }
    }
    ~E() {
        // SAFETY: test counter.
        unsafe { destroyed += 1; }
    }
    E(move E o) { id = o.id; }
    void operator=(move E o) { id = o.id; }
}

struct Pair {
    E a;
    E b;
    Pair(int x) : a(x), b(x + 1) { }
}

struct Thrower {
    E a;
    E b;
    Thrower(int x) : a(1), b(2) { }
}

struct D {
    int id;
    D() {
        // SAFETY: test counter.
        unsafe { made += 1; }
        id = 0;
    }
    D(int n) {
        // SAFETY: test counter.
        unsafe { made += 1; }
        id = n;
    }
}

struct Once {
    D d;
    Once() : d(7) { }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        {
            Pair p = Pair(10);
            printf(c"%d %d %d\n", p.a.id, p.b.id, made);
        }
        printf(c"pair destroyed %d\n", destroyed);

        int before = made;
        {
            Once o = Once();
            printf(c"once %d %d\n", o.d.id, made - before);
        }

        destroyed = 0;
        int caught = 0;
        try {
            Thrower t = Thrower(0);
        } catch (Boom e) {
            caught = 1;
        }
        printf(c"throw caught %d destroyed %d\n", caught, destroyed);
    }
    return 0;
}

