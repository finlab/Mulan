unit exception_dynamic_bad_throw;

use cstd.stdio;

interface I {
    int code() const;
}

class Plain : I {
    Plain() { }
    int code() const { return 1; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        dynamic I d = new Plain();
        try {
            throw d;
        } catch (TypeCastException e) {
            puts(c"bad throw");
            return 0;
        }
    }
    return 1;
}
