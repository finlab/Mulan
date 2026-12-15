unit para_this_shared;

use cstd.stdio;

shared class Counter {
private:
    int n;
public:
    Counter(int x) { n = x; }
    void inc() { lock { n += 1; } }
    void go() { para { { inc(); } { inc(); } } }
    int get() const { lock { return n; } }
}

int main() {
    Counter c = new Counter(0);
    c.go();
    if c.get() != 2 { return 1; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"para this shared ok"); }
    return 0;
}
