unit eh_pending_dtor_once;

use cstd.stdio;

unsafe int drops = 0;

nocopy nomove struct D {
    int id;
    D(int x) { id = x; }
    ~D() {
        // SAFETY: single-threaded test counter.
        unsafe { drops += 1; }
    }
}

const class E : Exception {
    E() { }
}

void throw_now() {
    // SAFETY: the test deliberately throws.
    unsafe { throw new E(); }
}

void callee() {
    D d = D(1);
    throw_now();
}

void outer() {
    D top = D(2);
    {
        D inner = D(3);
        throw_now();
    }
}

int main() {
    // SAFETY: single-threaded test counters and output.
    unsafe {
        drops = 0;
        try { callee(); } catch (E e) { }
        if drops != 1 { return 1; }
        try { outer(); } catch (E e) { }
        if drops != 3 { return 2; }
        puts(c"pending eh dtor ok");
    }
    return 0;
}
