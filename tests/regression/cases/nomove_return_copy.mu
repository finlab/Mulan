unit nomove_return_copy;

use cstd.stdio;

// Returning a whole local of a `nomove` manual-lifecycle struct must copy, not
// transfer storage: the copy constructor runs for the return value, so `n` gains one
// per copy (decision A, 2026-12-09). The class field makes the struct managed, which is
// the shape the return-elision transfer used to take.

unsafe int copies;

class Payload {
    int v;
    Payload(int x) { v = x; }
}

nomove struct Counter {
    Payload data;
    int n;

    Counter(Payload p) {
        data = p;
        n = 0;
    }

    Counter(const ref Counter other) {
        data = other.data;
        n = other.n + 1;
        // SAFETY: the test driver only mutates its own counter.
        unsafe { copies = copies + 1; }
    }

    void operator=(const ref Counter other) {
        data = other.data;
        n = other.n + 1;
    }

    ~Counter() {}
}

Counter keep(Counter value) {
    Counter local = value;
    return local;
}

int main() {
    // SAFETY: the test driver only writes to stdout and touches its own counter.
    unsafe {
        Counter base = Counter(new Payload(7));
        Counter got = keep(base);
        // base -> parameter copy (+1), local copy (+1), return copy (+1).
        if got.n != 3 { printf(c"return copy count %d\n", got.n); return 1; }
        if copies != 3 { printf(c"copy hook count %d\n", copies); return 1; }
        puts(c"nomove return copy ok");
    }
    return 0;
}
