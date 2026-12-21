unit generic_const_contract;

use cstd.stdio;

interface Sized {
    int size() const;
}

struct Good : Sized {
    int n;
    Good() { n = 4; }
    int size() const { return n; }
}

int probe<T>(T x) where T: Sized { return x.size(); }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Good g = Good();
        if probe(g) != 4 { puts(c"probe"); return 1; }
        puts(c"generic const contract ok");
    }
    return 0;
}