unit contract_self_nominal;

use cstd.stdio;

interface IPair {
    bool same(Self o);
}

struct S : IPair {
    int n;
    bool same(S o) { return n == o.n; }
}

class C : IPair {
    int n;
    C() { n = 0; }
    bool same(C o) { return this.n == o.n; }
}

bool both<T>(T a, T b) where T: IPair { return a.same(b); }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        S s1 = { 4 };
        S s2 = { 4 };
        if not both<S>(s1, s2) { printf(c"struct constraint failed\n"); return 1; }
        C c1 = new C();
        C c2 = new C();
        c1.n = 7;
        c2.n = 7;
        if not both<C>(c1, c2) { printf(c"class constraint failed\n"); return 2; }
        if not c1.same(c2) { printf(c"direct call failed\n"); return 3; }
        if not c1.same(c1) { printf(c"identity compare failed\n"); return 4; }
        printf(c"self nominal ok\n");
    }
    return 0;
}