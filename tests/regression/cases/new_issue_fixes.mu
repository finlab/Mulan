unit new_issue_fixes;

use cstd.stdio;

struct Buf {
    private int[4] data;
    int operator[](isize i) const { return data[i]; }
    ref int operator[](isize i) { return data[i]; }
}

class C { public int v; C() { v = 3; } }

class Box<T> {
    T value;
    Box(T v) { value = v; }
    U convert<U>((T) => U f) { return f(value); }
}

int f(C c) {
    match c {
        C x: { return x.v; }
        else: { return 0; }
    }
}

int main() {
    Buf b = {};
    b[1] = 7;
    const Buf cb = b;
    C c = new C();
    int r = 0;
    if c is C x { r = x.v; }
    Box<int> box = new Box<int>(4);
    int converted = box.convert(lambda (int v) => v * 2);
    // SAFETY: stdout only.
    unsafe { printf(c"%d %d %d %d\n", cb[1], r, f(c), converted); }
    return 0;
}
