unit shared_generic_class;

use cstd.stdio;

shared class Cell<T> {
private:
    T value;
public:
    Cell(T v) { value = v; }
    void add(T v) { lock { value = value + v; } }
    T get() const { lock { return value; } }
}

struct Holder<T> where T: sendable(T) {
    T value;
    Holder(T v) { value = v; }
    T get() const { return value; }
}

int main() {
    Cell<int> c = new Cell<int>(0);
    para {
        { c.add(1); }
        { c.add(2); }
    }
    if c.get() != 3 { return 1; }
    Holder<Cell<int>> h = Holder<Cell<int>>(c);
    if h.get() != c { return 2; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"generic shared ok"); }
    return 0;
}
