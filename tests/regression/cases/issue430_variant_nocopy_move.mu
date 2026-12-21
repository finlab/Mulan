unit issue430_variant_nocopy_move;

use cstd.stdio;

unsafe int live;

nocopy struct Owned {
    int v;
    Owned(int x) {
        v = x;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    Owned(move Owned other) {
        v = other.v;
        other.v = -1;
        // SAFETY: single-threaded test counter.
        unsafe { live += 1; }
    }
    ~Owned() {
        // SAFETY: single-threaded test counter.
        unsafe { live -= 1; }
    }
    void operator=(move Owned other) { v = other.v; other.v = -1; }
}

int main() {
    // SAFETY: the test owns its counter and stdout.
    unsafe {
        {
            Owned owned = Owned(7);
            Option<Owned> value = Some(move owned);
            match move value {
                Some(item): { if item.v != 7 { return 3; } }
                None: { return 4; }
            }
        }
        if live != 0 { return 5; }
        puts(c"variant nocopy move ok");
    }
    return 0;
}
