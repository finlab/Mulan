unit move_return;

use cstd.stdio;
use cstd.stdlib;

unsafe int moves;

nocopy struct Buf {
    int* p;

    Buf(int n) {
        // SAFETY: the test driver owns its buffers.
        unsafe { p = malloc(n as usize) as int*; }
    }

    ~Buf() {
        // SAFETY: the buffer is owned by this shell.
        unsafe { free(p as void*); }
    }

    Buf(move Buf o) {
        p = o.p;
        // The hook leaves the source destructible: it must not keep the buffer.
        o.p = null;
        // SAFETY: the test driver owns this counter.
        unsafe { moves = moves + 1; }
    }

    void operator=(move Buf o) {
        if p != null {
            // SAFETY: the destination's old buffer is owned by this value.
            unsafe { free(p as void*); }
        }
        p = o.p;
        o.p = null;
    }
}

Buf make(int n) {
    Buf b = Buf(n);
    return move b;
}

int take(Buf b) {
    if b.p != null { return 1; }
    return 0;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Buf a = make(8);
        if a.p == null { puts(c"return move"); return 1; }

        Buf c = Buf(16);
        int ok = take(move c);
        if ok != 1 { puts(c"pass move"); return 2; }

        printf(c"moves %d\n", moves);
        puts(c"move_return ok");
    }
    return 0;
}