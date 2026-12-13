unit shared_lock_basic;

use cstd.stdio;

shared class Counter {
private:
    int n;
public:
    Counter(int x) { n = x; }
    void inc() { lock { n += 1; } }
    int get() const { lock { return n; } }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Counter c = new Counter(1);
        c.inc();
        c.inc();
        if c.get() != 3 { puts(c"shared lock failed"); return 1; }
        puts(c"shared lock ok");
    }
    return 0;
}
