unit exception_generic;

use cstd.stdio;

const class Err : Exception {
    Err() { }
}

T recover<T>(T value) {
    try {
        if true {
            // SAFETY: the test deliberately throws inside a generic body.
            unsafe { throw new Err(); }
        }
    } catch (Err e) {
        return value;
    }
    return value;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        printf(c"%d\n", recover<int>(7));
    }
    return 0;
}