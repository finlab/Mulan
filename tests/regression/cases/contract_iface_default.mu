unit contract_iface_default;

use cstd.stdio;

interface IVal {
    int val();
    int twice() { return val() * 2; }
}

struct Item : IVal {
    int n;
    int val() { return n; }
}

int useit<T>(T x) where T: IVal { return x.twice(); }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Item i = {};
        i.n = 21;
        if useit<Item>(i) != 42 {
            puts(c"materialized default did not satisfy the constraint");
            return 1;
        }
        puts(c"iface default contract ok");
    }
    return 0;
}