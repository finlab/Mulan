unit short_circuit_loop_conditions;

use cstd.stdio;

struct Pair {
    public int n;
    public bool done;
    public Pair(int n_arg, bool done_arg) { n = n_arg; done = done_arg; }
}

struct Holder {
private:
    Pair pair;
public:
    public Holder(int n, bool done) { pair = Pair(n, done); }
    public ref Pair get() { return pair; }
}

int main() {
    Holder h = Holder(0, false);
    int a = 0;
    while h.get().n == 0 and not h.get().done {
        a += 1;
        h.get().n = 1;
        if a > 10 { break; }
    }
    if a != 1 { return 1; }
    Holder g = Holder(0, true);
    int b = 0;
    while g.get().n == 0 or g.get().done {
        b += 1;
        g.get().n = 1;
        g.get().done = false;
        if b > 10 { break; }
    }
    if b != 1 { return 2; }
    Holder skip = Holder(1, false);
    int c = 0;
    while skip.get().n == 0 and not skip.get().done { c += 1; }
    if c != 0 { return 3; }
    Holder f = Holder(0, false);
    int d = 0;
    for (int i = 0; f.get().n == 0 or f.get().done; i += 1) {
        d += 1;
        f.get().n = 1;
        if d > 10 { break; }
    }
    if d != 1 { return 4; }
    // SAFETY: test-driver output through C stdio.
    unsafe { puts(c"short circuit loop conditions ok"); }
    return 0;
}
