unit catch_binding_scope;

use cstd.stdio;

const class PayloadErr : Exception {
public:
    const int v;
    PayloadErr(int x) : v(x) { }
}

// A catch binding is scoped to its clause: it may shadow an outer local without
// overwriting it, and later locals may reuse the name (05 S05.2.R04.5).
int main() {
    PayloadErr e = new PayloadErr(7);
    int seen = 0;
    try {
        throw new PayloadErr(9);
    } catch (PayloadErr e) {
        // SAFETY: probe driver reads a field of a live exception object.
        unsafe { seen = e.v; }
    }
    int after = e.v;
    try {
        throw new PayloadErr(3);
    } catch (Exception inner) {
        seen += 3;
    }
    int inner = 5;
    // SAFETY: probe driver prints through C stdio.
    unsafe { printf(c"seen=%d after=%d inner=%d\n", seen, after, inner); }
    return 0;
}
