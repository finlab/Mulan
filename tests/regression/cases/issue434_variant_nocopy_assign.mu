unit issue434_variant_nocopy_assign;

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

struct Holder {
    Option<Owned> slot;
}

int main() {
    // SAFETY: the test owns its counter and stdout.
    unsafe {
        {
            Option<Owned> q = None;
            q = Some(Owned(2));
            if not q.is_some() { return 1; }
            q = Some(Owned(4));
            if (move q).unwrap().v != 4 { return 2; }

            Holder h = {None};
            h.slot = Some(Owned(5));
            if (move h.slot).unwrap().v != 5 { return 3; }
        }
        if live != 0 { return 4; }
        puts(c"variant nocopy assign ok");
    }
    return 0;
}
