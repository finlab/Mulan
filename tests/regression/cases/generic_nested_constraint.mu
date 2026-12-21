// generic_nested_constraint — generic parameter constraints may contain nested generic
// type arguments closed by `>>` (struct/class/union generic parameter lists split the
// shift token into two `>` delimiters).
unit generic_nested_constraint;

use cstd.stdio;

interface IThing<T> {
    T get() const;
}

struct BoxInt : IThing<int> {
    public int v;
    public int get() const { return v; }
}

struct Holder<T, C> : IThing<T> where C: IThing<T> {
    private C inner;
    public Holder(C inner) { this.inner = move inner; }
    public T get() const { return inner.get(); }
}

type Alias<U> where U: IThing<int> = Holder<int, U>;

union UInt<U> where U: IThing<int> {
    int v;
}

int read_thing<T>(const ref T value) where T: IThing<int> {
    return value.get();
}

int main() {
    BoxInt b = {5};
    Holder<int, BoxInt> h = Holder<int, BoxInt>(b);
    Alias<BoxInt> a = Holder<int, BoxInt>(b);
    UInt<BoxInt> u = {};
    u.v = 9;
    if h.get() != 5 or a.get() != 5 or read_thing(b) != 5 or u.v != 9 {
        return 1;
    }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"generic nested constraint ok"); }
    return 0;
}
