unit dynamic_null_as;

use cstd.stdio;

interface I { int get() const; }
class C : I {
    public int v;
    C(int x) { v = x; }
    int get() const { return v; }
}

int main() {
    dynamic I d = null;
    C x = d as C;
    if x != null { return 1; }
    dynamic I e = d as I;
    if e != null { return 2; }

    dynamic I live = new C(5);
    C y = live as C;
    if y == null or y.get() != 5 { return 3; }
    dynamic I same = live as I;
    if same == null or same.get() != 5 { return 4; }
    // SAFETY: test driver writes to stdout through C stdio.
    unsafe { puts(c"dynamic null as ok"); }
    return 0;
}
