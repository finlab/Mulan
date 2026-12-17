unit unit_init_order;

use cstd.stdio;

nocopy nomove struct D {
    int id;
    D(int i) {
        id = i;
        // SAFETY: the test driver owns stdout.
        unsafe { putchar('0' + id as char); }
    }
    ~D() {
        // SAFETY: the test driver owns stdout.
        unsafe { putchar('0' + id as char); putchar('d'); }
    }
}

class C {
    C() {
        // SAFETY: the test driver owns stdout.
        unsafe { putchar('C'); }
    }
    ~C() {
        // SAFETY: the test driver owns stdout.
        unsafe { putchar('c'); }
    }
}

unsafe D a = D(1);
unsafe D b = D(2);
const D c = D(3);
unsafe C handle = new C();

int main() {
    // SAFETY: the test driver owns stdout.
    unsafe { putchar('M'); putchar('\n'); }
    return 0;
}
