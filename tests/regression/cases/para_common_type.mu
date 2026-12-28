unit para_common_type;

use cstd.stdio;

interface I {
    int id() const;
}

class C : I {
    int v;
    C(int x) { v = x; }
    int id() const { return v; }
}

dynamic I make_i() { return new C(2); }

int main() {
    int ok = 0;

    auto mixed = para {
        { 1 }
        { 2.5 }
    };
    if mixed[0] == 1.0 and mixed[1] == 2.5 { ok += 1; }

    int a = 3;
    int b = 4;
    double[2] target = para {
        { a }
        { b }
    };
    if target[0] == 3.0 and target[1] == 4.0 { ok += 1; }

    auto block_local = para {
        {
            const int t = 2;
            t + 1
        }
        { 2.5 }
    };
    if block_local[0] == 3.0 and block_local[1] == 2.5 { ok += 1; }

    bool caught = false;
    try {
        auto ignored_diverge = para {
            { throw new IndexException(); }
            { 2.5 }
        };
        if ignored_diverge[0] == 0.0 { return 1; }
    } catch (IndexException e) {
        caught = true;
    }
    if caught { ok += 1; }

    auto interfaces = para {
        { new C(1) }
        { make_i() }
    };
    if interfaces[0].id() == 1 and interfaces[1].id() == 2 { ok += 1; }

    // SAFETY: test driver only writes to stdout.
    unsafe { printf(c"ok=%d\n", ok); }
    return 0;
}
