unit exception_null_throw;

use cstd.stdio;

const class Err : Exception {
    Err() { }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Err missing = null;
        try {
            throw missing;
        } catch (NullReferenceError error) {
            puts(c"null throw");
            return 0;
        }
    }
    return 1;
}
