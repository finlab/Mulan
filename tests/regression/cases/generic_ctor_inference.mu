unit generic_ctor_inference;

use cstd.stdio;
use std.string;

struct Box<T> {
    T value;
}

class CBox<T> {
public:
    T value;
    CBox(T v) { value = v; }
}

struct Pair<T, U> {
    T a;
    U b;
}

struct WithCtor<T> {
    T v;
    WithCtor(T x) : v(x) {}
}

// A bare generic struct/class construction without a target type infers its type
// arguments from the aggregate fields or constructor parameters (10 S10.4.R02.1/R02.3).
int main() {
    auto b = Box(3);
    auto c = new CBox(4);
    auto p = Pair(1, "x");
    auto w = WithCtor(5L);
    // SAFETY: probe driver prints through C stdio.
    unsafe {
        printf(c"b=%d c=%d p=%d:%s w=%lld\n", b.value, c.value, p.a, p.b.cstr(),
               w.v as long);
    }
    return 0;
}
