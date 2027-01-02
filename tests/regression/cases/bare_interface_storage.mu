unit bare_interface_storage;

use cstd.stdio;

interface I { int get() const; }
interface J : I { }
interface IG<T> { T get() const; }

#if sizeof(I) == 3 * sizeof(int*) and is_reference(I) and not is_pod(I) and not sendable(I) and not has_default(I) { const int I_LAYOUT_OK = 1; }
#if sizeof(IG<int>) == sizeof(I) and is_reference(IG<int>) and not is_pod(IG<int>) { const int I_GENERIC_LAYOUT_OK = 1; }

class A : I {
    public int v;
    A(int x) { v = x; }
    int get() const { return v; }
}

class B : J {
    public int v;
    B(int x) { v = x; }
    int get() const { return v; }
}

type View = I;

struct Holder {
    public I inner;
}

I make(int n) {
    if n == 0 { return new A(3); }
    return new B(4);
}

int take(I value) { return value.get(); }

int main() {
    I a = new A(5);
    I b = new B(6);
    Holder h = Holder(inner = a);
    I[] items = [a, b];
    Option<I> opt = Some(b);
    View view = a;
    if take(a) != 5 or take(h.inner) != 5 { return 1; }
    if take(items[0]) + take(items[1]) != 11 { return 2; }
    if make(0).get() != 3 or make(1).get() != 4 { return 3; }
    int picked = match opt {
        Some(x): x.get();
        None: 0;
    };
    if picked != 6 or view.get() != 5 { return 4; }
    if a is B { return 5; }
    if b is I and a is I { }
    I missing = null;
    if missing != null { return 6; }
    if I_LAYOUT_OK + I_GENERIC_LAYOUT_OK != 2 { return 7; }
    // SAFETY: test driver writes to stdout through C stdio.
    unsafe { puts(c"bare interface storage ok"); }
    return 0;
}
