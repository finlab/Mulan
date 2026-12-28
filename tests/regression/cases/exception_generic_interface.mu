unit exception_generic_interface;

use cstd.stdio;

interface Marker {}

const class GErr<T> : Marker, Exception {
public:
    public GErr() { }
}

int main() {
    int caught_root = 0;
    int caught_marker = 0;
    int caught_exact = 0;
    // SAFETY: the test deliberately throws.
    unsafe {
        try {
            throw new GErr<int>();
        } catch (Exception error) {
            caught_root = 1;
        }
        try {
            throw new GErr<int>();
        } catch (Marker error) {
            caught_marker = 1;
        }
        try {
            throw new GErr<int>();
        } catch (GErr<int> error) {
            caught_exact = 1;
        }
    }
    // SAFETY: stdout only.
    unsafe { printf(c"root=%d marker=%d exact=%d\n", caught_root, caught_marker, caught_exact); }
    return 0;
}
