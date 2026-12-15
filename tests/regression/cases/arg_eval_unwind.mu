unit arg_eval_unwind;

use cstd.stdio;

unsafe int live;

class Res {
    Res() {
        // SAFETY: test counter.
        unsafe { live += 1; }
    }
    ~Res() {
        // SAFETY: test counter.
        unsafe { live -= 1; }
    }
}

const class Err : Exception {
    Err() { }
}

Res mk() { return new Res(); }

int boom() {
    // SAFETY: deliberate throw.
    unsafe { throw new Err(); }
    return 0;
}

int sink(Res a, int b) { return 0; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        try {
            sink(mk(), boom());
        } catch (Err e) {
        }
        if live != 0 { printf(c"argument leak %d\n", live); return 1; }
        puts(c"arg eval unwind ok");
    }
    return 0;
}
