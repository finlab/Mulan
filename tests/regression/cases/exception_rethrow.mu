unit exception_rethrow;

use cstd.stdio;

const class BaseErr : Exception {
    const int code;
    BaseErr(int c) : code(c) { }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        try {
            throw new BaseErr(5);
        } catch (BaseErr e) {
            try {
                throw e;
            } catch (BaseErr e2) {
                printf(c"re %d\n", e2.code);
            }
        }
    }
    return 0;
}
