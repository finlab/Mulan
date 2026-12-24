unit exception_dynamic_throw;

use cstd.stdio;

interface I {
    int code() const;
}

const class MyErr : I, Exception {
    private int v;

    MyErr(int x) { v = x; }
    int code() const { return v; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        dynamic I d = new MyErr(7);
        try {
            throw d;
        } catch (MyErr e) {
            printf(c"caught %d\n", e.code());
            return 0;
        }
    }
    return 1;
}
