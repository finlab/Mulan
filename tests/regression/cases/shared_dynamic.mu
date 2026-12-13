unit shared_dynamic;

use cstd.stdio;

interface IGet {
    int get() const;
}

shared class C : IGet {
private:
    int n;
public:
    C(int x) { n = x; }
    int get() const { lock { return n; } }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        dynamic IGet value = new C(9);
        if value.get() != 9 { puts(c"shared dynamic value failed"); return 1; }
        dynamic IGet copy = value;
        if copy.get() != 9 { puts(c"shared dynamic copy failed"); return 2; }
        puts(c"shared dynamic ok");
    }
    return 0;
}
