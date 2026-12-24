unit step7_new_array_unwind;
use cstd.stdio;

unsafe int ctors;
unsafe int dtors;

nocopy nomove struct S {
    int v;
    S() {
        // SAFETY: single-threaded test counter.
        unsafe { ctors += 1; }
        int n = 0;
        // SAFETY: single-threaded test counter.
        unsafe { n = ctors; }
        if n == 2 { throw new InvalidOperationException(); }
        v = 1;
    }
    ~S() {
        // SAFETY: single-threaded test counter.
        unsafe { dtors += 1; }
    }
}

int main() {
    int caught = 0;
    try { S[] arr = new S[3]; } catch (InvalidOperationException e) { caught = 1; }
    int d = 0;
    // SAFETY: single-threaded test counter.
    unsafe { d = dtors; }
    if caught != 1 or d != 1 { return 1; }
    return 0;
}
