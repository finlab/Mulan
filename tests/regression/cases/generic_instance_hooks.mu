unit generic_instance_hooks;

use cstd.stdio;

unsafe int copies;

struct M<T> {
    T v;
    M() { }
    M(const ref M<T> o) {
        v = o.v;
        // SAFETY: test counter.
        unsafe { copies += 1; }
    }
    M(move M<T> o) { v = o.v; }
    ~M() { }
    void operator=(const ref M<T> o) { v = o.v; }
    void operator=(move M<T> o) { v = o.v; }
}

int main() {
    // SAFETY: test driver.
    unsafe {
        M<int> a = M<int>();
        a.v = 5;
        M<int> b = a;
        printf(c"b=%d copies=%d\n", b.v, copies);
    }
    return 0;
}

