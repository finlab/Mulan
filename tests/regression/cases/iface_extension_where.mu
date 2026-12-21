unit iface_extension_where;

use cstd.stdio;

interface IShow<T> {
    String text() const;
}

struct Val : IShow<int> {
    public String text() const { return "v"; }
}

class Ref : IShow<int> {
    public String text() const { return "r"; }
}

// Generic interface extensions allow same-signature where overloads as an ordered group
// (decision 152; same rule as non-generic interface and type extensions).
extend IShow<T> {
    int kind() const { return 0; }
    int kind() const where T: is_value(T) { return 1; }
    int pick<U>(U x) where U: is_value(U) { return 1; }
    int pick<U>(U x) where U: is_reference(U) { return 2; }
}

int main() {
    Val v = Val();
    int a = v.kind();
    int b = v.pick(1);
    Ref r = new Ref();
    int c = r.pick(r);
    // SAFETY: probe driver prints through C stdio.
    unsafe { printf(c"kind=%d pick_val=%d pick_ref=%d\n", a, b, c); }
    return 0;
}
