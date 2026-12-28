unit const_ref_lifetime;

use cstd.stdio;

unsafe int made = 0;
unsafe int dropped = 0;
unsafe int live = 0;

nocopy nomove struct D {
    int v;
    D(int x) {
        v = x;
        // SAFETY: single-threaded test counters.
        unsafe { made += 1; live += 1; }
    }
    ~D() {
        // SAFETY: single-threaded test counters.
        unsafe { dropped += 1; live -= 1; }
    }
}

int take(const ref D d) { return d.v; }

int wrap(int x) {
    // The argument temporary lives to the end of the full expression, so it is still
    // alive while the caller's enclosing call runs.
    // SAFETY: single-threaded test counter check.
    unsafe { if live != 1 { return -1000; } }
    return x + 1;
}

bool positive(const ref D d) { return d.v > 0; }
bool below(const ref D d) { return d.v < 3; }

int main() {
    int x = wrap(take(D(5)));
    if x != 6 { return 1; }
    // SAFETY: single-threaded test counter check.
    unsafe { if made != 1 or dropped != 1 or live != 0 { return 2; } }

    if positive(D(1)) {
        // The condition temporary is released before the branch body runs.
        // SAFETY: single-threaded test counter check.
        unsafe { if made != 2 or dropped != 2 or live != 0 { return 3; } }
    } else {
        return 4;
    }

    int i = 0;
    while below(D(i)) {
        // Each condition test materializes a fresh temporary and releases it before the
        // loop body runs.
        // SAFETY: single-threaded test counter check.
        unsafe { if made != dropped or live != 0 { return 5; } }
        i += 1;
    }
    if i != 3 { return 6; }
    // SAFETY: single-threaded test counter check.
    unsafe { if made != 6 or dropped != 6 or live != 0 { return 7; } }

    for (int j = 0; below(D(j)); j += 1) {
        // SAFETY: single-threaded test counter check.
        unsafe { if made != dropped or live != 0 { return 8; } }
    }
    // SAFETY: single-threaded test counter check.
    unsafe { if made != 10 or dropped != 10 or live != 0 { return 9; } }

    // SAFETY: the test driver owns stdout.
    unsafe { puts(c"const ref lifetime ok"); }
    return 0;
}
