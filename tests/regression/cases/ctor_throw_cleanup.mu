unit ctor_throw_cleanup;

use cstd.stdio;

unsafe int made;
unsafe int destroyed;
unsafe int hits;

const class Boom : Exception {
    Boom() { }
}

nocopy struct P {
    int id;
    P(int n) {
        // SAFETY: test counter.
        unsafe { made += 1; }
        id = n;
    }
    ~P() {
        // SAFETY: test counter.
        unsafe { destroyed += 1; }
    }
    P(move P o) { id = o.id; }
    void operator=(move P o) { id = o.id; }
}

// Body throws after its member-init constructed p: p is dropped once, the object's own
// destructor never runs.
class Plain {
    P p;
    Plain(int x) : p(x) {
        // SAFETY: the test deliberately throws from a constructor body.
        unsafe { throw new Boom(); }
    }
}

// The target constructor throws: its cleanup drops p exactly once.
class TargetThrow {
    P p;
    TargetThrow(int x) : p(x) {
        // SAFETY: the test deliberately throws in the target constructor.
        unsafe { throw new Boom(); }
    }
    TargetThrow() : TargetThrow(2) { }
}

// The target returns, then the delegating body throws: p is dropped once by the
// delegating constructor's cleanup.
class BodyThrow {
    P p;
    BodyThrow(int x) : p(x) { }
    BodyThrow() : BodyThrow(3) {
        // SAFETY: the test deliberately throws after the target returned.
        unsafe { throw new Boom(); }
    }
}

// A struct constructor that throws is not a constructed object: its destructor must not run.
struct SThrow {
    int x;
    SThrow() {
        x = 1;
        // SAFETY: the test deliberately throws from a constructor.
        unsafe { throw new Boom(); }
    }
    ~SThrow() {
        // SAFETY: the test counter must not move.
        unsafe { destroyed += 1000; }
    }
    SThrow(const ref SThrow o) { x = o.x; }
    void operator=(const ref SThrow o) { x = o.x; }
    SThrow(move SThrow o) { x = o.x; }
    void operator=(move SThrow o) { x = o.x; }
}

// A class constructor that throws must not run its destructor either.
class DThrow {
    DThrow() {
        // SAFETY: the test deliberately throws from a constructor.
        unsafe { throw new Boom(); }
    }
    ~DThrow() {
        // SAFETY: the test counter must not move.
        unsafe { destroyed += 10000; }
    }
}

void note() {
    // SAFETY: test counter.
    unsafe { hits += 1; }
}

// A destructor called during unwinding can still call other functions normally.
class G {
    ~G() {
        note();
    }
}

void unwind_call() {
    G g = new G();
    // SAFETY: the test deliberately throws while a local is live.
    unsafe { throw new Boom(); }
}

int main() {
    // SAFETY: the test uses counters and stdout.
    unsafe {
        try {
            Plain a = new Plain(1);
        } catch (Boom e) {
            printf(c"plain %d %d\n", made, destroyed);
        }
        try {
            TargetThrow b = new TargetThrow();
        } catch (Boom e) {
            printf(c"target %d %d\n", made, destroyed);
        }
        try {
            BodyThrow c = new BodyThrow();
        } catch (Boom e) {
            printf(c"body %d %d\n", made, destroyed);
        }
        try {
            SThrow s = SThrow();
        } catch (Boom e) {
            printf(c"struct %d\n", destroyed);
        }
        try {
            DThrow d = new DThrow();
        } catch (Boom e) {
            printf(c"class %d\n", destroyed);
        }
        try {
            unwind_call();
        } catch (Boom e) {
            printf(c"unwind %d\n", hits);
        }
        puts(c"ctor throw cleanup ok");
    }
    return 0;
}
