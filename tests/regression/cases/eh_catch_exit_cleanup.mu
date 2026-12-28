unit eh_catch_exit_cleanup;

use cstd.stdio;

// SAFETY: test counter.
unsafe int live = 0;

const class E : Exception {
    E()   { // SAFETY: test counter.
    unsafe { live += 1; } }
    ~E()  { // SAFETY: test counter.
    unsafe { live -= 1; } }
}

int run_continue() {
    int total = 0;
    int i = 0;
    while i < 5 {
        i += 1;
        try {
            throw new E();
        } catch (E e) {
            total += 1;
            continue;
        }
    }
    return total;
}

int main() {
    // SAFETY: test fixture exercises catch exits; stdout only.
    unsafe {
        try {
            try { throw new E(); } catch (E e) { throw new E(); }
        } catch (E e) { }
        printf(c"nested live=%d\n", live);
        live = 0;
        try {
            try { throw new E(); } catch (E e) { throw; }
        } catch (E e) { }
        printf(c"rethrow live=%d\n", live);
        live = 0;
        try { throw new E(); } catch (E e) { }
        printf(c"normal live=%d\n", live);
        live = 0;
        const int r = run_continue();
        printf(c"continue r=%d live=%d\n", r, live);
        fflush(null);
    }
    return 0;
}
