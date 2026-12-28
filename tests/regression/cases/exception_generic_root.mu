unit exception_generic_root;

use cstd.stdio;

const class GErr<T> : Exception {
public:
    public GErr() { }
}

int main() {
    int caught = 0;
    // SAFETY: the test deliberately throws.
    unsafe {
        try {
            throw new GErr<int>();
        } catch (Exception error) {
            caught = 1;
        }
    }
    // SAFETY: stdout only.
    unsafe { printf(c"caught=%d\n", caught); }
    return 0;
}
