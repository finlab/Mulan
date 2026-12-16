unit step7_new_array_default;
use cstd.stdio;

unsafe int ctors;

struct S {
    int v;
    S() {
        // SAFETY: single-threaded test counter.
        unsafe { ctors += 1; }
        v = 9;
    }
}

int main() {
    S[] arr = new S[3];
    int c = 0;
    // SAFETY: single-threaded test counter.
    unsafe { c = ctors; }
    if c != 3 or arr[2].v != 9 { return 1; }
    return 0;
}
