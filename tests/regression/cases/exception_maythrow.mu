unit exception_maythrow;

use cstd.stdio;

const class E : Exception {
    E() { }
}

int leaf(int x) {
    return x + 1;
}

int fact(int n) {
    if n <= 1 { return 1; }
    return n * fact(n - 1);
}

void boom() {
    // SAFETY: the test deliberately throws.
    unsafe { throw new E(); }
}

int main() {
    int a = leaf(1);
    int b = fact(5);
    String s = "abc";
    int n = s.length() as int;
    // SAFETY: the test uses stdout.
    unsafe {
        try {
            boom();
        } catch (E e) {
            printf(c"%d %d %d\n", a, b, n);
        }
    }
    return 0;
}
