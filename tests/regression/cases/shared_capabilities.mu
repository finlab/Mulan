unit shared_capabilities;

use cstd.stdio;

// Fully shareable: every mutable access is locked, so the handle may cross tasks.
shared class Counter {
private:
    int n;
public:
    Counter(int x) { n = x; }
    void inc() { lock { n += 1; } }
    int get() const { lock { return n; } }
}

// const_shareable only: the const view reads a const field, while the non-const method mutates
// without a lock, so only the const view may cross tasks.
shared class Config {
private:
    int hits;
public:
    const int id;
    Config(int x) : id(x) { hits = 0; }
    void hit() { hits += 1; }
    int get_id() const { return id; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Counter c = new Counter(0);
        para {
            { c.inc(); }
            { c.inc(); }
        }
        if c.get() != 2 { puts(c"shared capability counter failed"); return 1; }

        const Config view = new Config(7);
        int[2] values = para {
            { view.get_id() }
            { view.get_id() }
        };
        if values[0] != 7 or values[1] != 7 {
            puts(c"shared capability config failed");
            return 1;
        }
        puts(c"shared capabilities ok");
    }
    return 0;
}
