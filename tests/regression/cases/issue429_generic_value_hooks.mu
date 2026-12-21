unit issue429_generic_value_hooks;

use cstd.stdio;

unsafe int copies;
unsafe int moves;
unsafe int live;

struct T {
    int v;
    T() {
        v = 0;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    T(int x) {
        v = x;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    T(const ref T o) {
        v = o.v;
        // SAFETY: single-threaded test counter.
        unsafe { copies += 1; live += 1; }
    }
    T(move T o) {
        v = o.v;
        o.v = -1;
        // SAFETY: single-threaded test counter.
        unsafe { moves += 1; live += 1; }
    }
    void operator=(const ref T o) { v = o.v; }
    void operator=(move T o) { v = o.v; o.v = -1; }
    ~T() {
        // SAFETY: single-threaded test counter.
        unsafe { live -= 1; }
    }
}

int take_generic<U>(U value) { return 1; }

struct Holder {
    T t;
    int take_generic<U>(U value) { return 1; }
}

int main() {
    // SAFETY: the test owns its counters and stdout.
    unsafe {
        {
            T a = T(1);
            int c0 = copies;
            int m0 = moves;
            if take_generic(a) != 1 { return 1; }
            if copies != c0 + 1 { return 2; }
            if take_generic(move a) != 1 { return 3; }
            if moves != m0 + 1 { return 4; }
            if live != 1 { return 5; }
        }
        if live != 0 { return 6; }
        {
            Holder h = Holder();
            T b = T(2);
            int c0 = copies;
            int m0 = moves;
            if h.take_generic(b) != 1 { return 7; }
            if copies != c0 + 1 { return 8; }
            if h.take_generic(move b) != 1 { return 9; }
            if moves != m0 + 1 { return 10; }
        }
        if live != 0 { return 11; }
        puts(c"generic value hooks ok");
    }
    return 0;
}
