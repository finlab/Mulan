unit ctor_handle_field_cleanup;

use cstd.stdio;

unsafe int live;

const class Boom : Exception {
    Boom() { }
}

class C {
    ~C() {
        // SAFETY: test counter.
        unsafe { live -= 1; }
    }
}

class Holder {
    C c;
    Holder() {
        c = new C();
        // SAFETY: test counter.
        unsafe { live += 1; }
        // SAFETY: the test deliberately throws after assigning a handle field.
        unsafe { throw new Boom(); }
    }
}

int main() {
    // SAFETY: the test uses stdout.
    unsafe {
        try {
            Holder h = new Holder();
        } catch (Boom e) {
            printf(c"live=%d\n", live);
        }
    }
    return 0;
}
