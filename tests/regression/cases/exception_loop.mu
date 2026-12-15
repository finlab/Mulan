unit exception_loop;

use cstd.stdio;

const class Err : Exception {
    Err() { }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int i = 0;
        while i < 3 {
            try {
                if i == 1 { throw new Err(); }
                printf(c"ok%d\n", i);
            } catch (Err e) {
                printf(c"caught%d\n", i);
            }
            i += 1;
        }
    }
    return 0;
}
