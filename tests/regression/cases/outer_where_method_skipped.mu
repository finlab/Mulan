unit outer_where_method_skipped;

use cstd.stdio;

nocopy struct M { public int v; }

struct Box<T> {
    public T* p;
    Box(T* x) { p = x; }
    Box<T> clone() const where T: copyable(T) {
        // SAFETY: caller keeps the referenced value alive across the call.
        unsafe { T copy = *p; }
        return Box<T>(p);
    }
}

int main() {
    M m = M();
    Box<M> held = Box<M>(&m);
    int v = 3;
    Box<int> good = Box<int>(&v);
    Box<int> cloned = good.clone();
    // SAFETY: cloned pointers reference live driver locals.
    unsafe {
        if *cloned.p != 3 { return 1; }
        puts(c"outer where method skipped ok");
    }
    return 0;
}
