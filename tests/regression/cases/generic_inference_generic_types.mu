unit generic_inference_generic_types;

use cstd.stdio;

variant Maybe<T> {
    Some T;
    None;
}

union Slot<T> {
    T value;
    int raw;
}

interface IGetter<U> {
    U get();
}

class G : IGetter<int> {
    int v;
    G(int x) { v = x; }
    int get() { return v; }
}

Maybe<U> wrap_value<U>(U value) {
    return Maybe<U>.Some(value);
}

U read_slot<U>(Slot<U> s) {
    return s.value;
}

U read_getter<U>(IGetter<U> g) {
    return g.get();
}

int main() {
    Maybe<int> m = wrap_value(4);
    int mv = match m {
        Maybe<int>.Some(x): x;
        Maybe<int>.None: 0;
    };
    Slot<int> s = Slot<int>(3);
    int sv = read_slot(s);
    G g = new G(5);
    IGetter<int> ig = g;
    int gv = read_getter(ig);
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        printf(c"%d %d %d\n", mv, sv, gv);
        if mv != 4 or sv != 3 or gv != 5 { return 1; }
    }
    return 0;
}
