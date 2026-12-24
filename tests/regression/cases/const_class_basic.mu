unit const_class_basic;

use cstd.stdio;

const class E : Exception {
private:
    int a;
    int b;

    private void setup_b(int x) {
        b = a + x;
    }

public:
    E(int x) {
        a = x;
        setup_b(x);
    }

    int total() const { return a + b; }

    static E make(int x) { return new E(x); }
    static int read(const ref E value) { return value.total(); }
}

bool const_type<T>() where T: is_const(T) {
    return true;
}

int main() {
    if not const_type<E>() {
        return 9;
    }
    const E held = E.make(2);
    if E.read(held) != 6 { return 8; }
    try {
        throw held;
    } catch (E e) {
        // SAFETY: stdout only.
        unsafe { printf(c"%d\n", e.total()); }
        if e.total() == 6 { return 0; }
        return 1;
    }
    return 2;
}
