unit ctor_body_field_cleanup;

use cstd.stdio;

unsafe int destroyed;

const class Boom : Exception {
    Boom() { }
}

nocopy struct P {
    int id;
    P(int n) { id = n; }
    ~P() {
        // SAFETY: test counter.
        unsafe { destroyed += 1; }
    }
    P(move P o) { id = o.id; }
    void operator=(move P o) { id = o.id; }
}

class BodyAssign {
    P p;
    BodyAssign() {
        p = P(4);
        // SAFETY: the test deliberately throws after assigning the field.
        unsafe { throw new Boom(); }
    }
}

int main() {
    // SAFETY: the test uses stdout.
    unsafe {
        try {
            BodyAssign b = new BodyAssign();
        } catch (Boom e) {
            // Two destructor runs are correct: the constructor's temporary `P(4)` is
            // destroyed at the end of its statement, and the assigned field is destroyed by
            // the constructor unwind cleanup.
            printf(c"destroyed=%d\n", destroyed);
        }
    }
    return 0;
}
