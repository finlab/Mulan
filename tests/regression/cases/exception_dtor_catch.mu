unit exception_dtor_catch;

use cstd.stdio;

unsafe int hits;

const class E : Exception {
    E() { }
}

void risky() {
    // SAFETY: the test deliberately throws.
    unsafe { throw new E(); }
}

class G {
    ~G() {
        try {
            risky();
        } catch (E e) {
            // SAFETY: test counter.
            unsafe { hits += 1; }
        }
    }
}

void boom() {
    G g = new G();
    // SAFETY: the test deliberately throws while a local is live.
    unsafe { throw new E(); }
}

int main() {
    // SAFETY: the test uses stdout.
    unsafe {
        try {
            boom();
        } catch (E e) {
            printf(c"%d\n", hits);
        }
    }
    return 0;
}
