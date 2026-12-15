unit exception_owner;

use cstd.stdio;

unsafe int live;

const class E : Exception {
    E() {
        // SAFETY: test counter.
        unsafe { live += 1; }
    }
    ~E() {
        // SAFETY: test counter.
        unsafe { live -= 1; }
    }
}

int main() {
    // SAFETY: test driver.
    unsafe {
        try {
            throw new E();
        } catch (E e) {
            printf(c"in %d\n", live);
        }
        printf(c"out %d\n", live);
    }
    return 0;
}
