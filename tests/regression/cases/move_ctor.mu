unit move_ctor;

use cstd.stdio;
use cstd.stdlib;

unsafe int moves;
unsafe int live;

nocopy struct Buf {
    int* p;

    Buf(int n) {
        // SAFETY: the test driver allocates and releases its own buffer.
        unsafe { p = malloc(n as usize) as int*; }
    }

    ~Buf() {
        // SAFETY: the buffer is owned by this value.
        unsafe { free(p as void*); }
    }

    Buf(move Buf o) {
        p = o.p;
        // The hook leaves the source destructible: it must not keep the buffer.
        o.p = null;
        // SAFETY: the test driver owns these counters.
        unsafe {
            moves = moves + 1;
            live = live + 1;
        }
    }

    void operator=(move Buf o) {
        p = o.p;
        o.p = null;
        // SAFETY: the test driver owns these counters.
        unsafe { moves = moves + 1; }
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        {
            Buf a = Buf(16);
            if a.p == null { puts(c"alloc"); return 1; }

            Buf b = move a;
            if b.p == null { puts(c"destination empty"); return 2; }
            if moves != 1 { puts(c"move count"); return 3; }
        }
        if live != 1 { puts(c"live"); return 4; }

        printf(c"moves %d live %d\n", moves, live);
        puts(c"move_ctor ok");
    }
    return 0;
}