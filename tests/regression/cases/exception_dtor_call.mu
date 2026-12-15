unit exception_dtor_call;

use cstd.stdio;

unsafe int live;

const class Err : Exception {
    Err() { }
}

class Guard {
    Guard() {
        // SAFETY: test counter.
        unsafe { live += 1; }
    }
    void bump() {
        // SAFETY: test counter.
        unsafe { live -= 1; }
    }
    ~Guard() {
        bump();
    }
}

void boom() {
    Guard g = new Guard();
    // SAFETY: the test deliberately throws while a local is live.
    unsafe { throw new Err(); }
}

int main() {
    // SAFETY: the test uses stdout.
    unsafe {
        try {
            boom();
        } catch (Err e) {
            printf(c"%d\n", live);
        }
    }
    return 0;
}
