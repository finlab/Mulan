unit rethrow_nested;

use cstd.stdio;

unsafe int hits;

const class A : Exception {
    A() { }
}

const class B : Exception {
    B() { }
}

void inner() {
    // SAFETY: the test deliberately throws and catches a different exception.
    unsafe {
        try {
            throw new B();
        } catch (B b) {
            hits += 1;
        }
    }
}

void outer() {
    // SAFETY: the test deliberately throws.
    unsafe {
        try {
            throw new A();
        } catch (A a) {
            inner();
            // Must rethrow A, not the B caught by the nested handler.
            throw;
        }
    }
}

int main() {
    // SAFETY: the test uses stdout and its own counter.
    unsafe {
        try {
            outer();
        } catch (B b) {
            puts(c"wrong: caught B");
        } catch (A a) {
            printf(c"nested ok hits=%d\n", hits);
        }

        int plain = 0;
        try {
            try {
                throw new A();
            } catch (A a) {
                throw;
            }
        } catch (A a) {
            plain = 1;
        }
        printf(c"plain=%d\n", plain);

        // An interface catch captures the concrete tag too, so a rethrow stays A.
        try {
            try {
                throw new A();
            } catch (Exception e) {
                inner();
                throw;
            }
        } catch (B b) {
            puts(c"wrong: caught B");
        } catch (A a) {
            printf(c"iface ok hits=%d\n", hits);
        }
    }
    return 0;
}
