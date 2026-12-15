unit exception_nested;

use cstd.stdio;

const class BaseErr : Exception {
    BaseErr() { }
}

const class OtherErr : Exception {
    OtherErr() { }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        try {
            try {
                throw new BaseErr();
            } catch (OtherErr e) {
                puts(c"inner");
            }
            puts(c"missed");
        } catch (BaseErr e) {
            puts(c"outer");
        }
    }
    return 0;
}
