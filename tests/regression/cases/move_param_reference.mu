unit move_param_reference;

use cstd.stdio;

// `move T` parameters and move hooks take a reference to the caller's value: the callee
// mutates that object, the compiler never zeroes the source, and the source is still
// destroyed exactly once in its own scope (S06.1.R02.2, S07.4.R02.10/11).

unsafe int live;
unsafe int move_ctors;
unsafe int moved_from_dtors;
unsafe int saw_42;

struct S {
    int id;
    S(int v) {
        id = v;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }
    S(const ref S o) {
        id = o.id;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }
    void operator=(const ref S o) {
        id = o.id;
    }
    S(move S o) {
        id = o.id;
        o.id = -1;
        // SAFETY: the test driver owns these counters.
        unsafe { live += 1; move_ctors += 1; }
    }
    void operator=(move S o) {
        id = o.id;
        o.id = -1;
    }
    ~S() {
        // SAFETY: the test driver owns these counters.
        unsafe {
            live -= 1;
            if (id == -1) { moved_from_dtors += 1; }
            if (id == 42) { saw_42 += 1; }
        }
    }
}

void take(move S s) {
    // The parameter is a reference to the caller's value.
    s.id = 42;
}

int main() {
    // SAFETY: the test driver owns the counters and only writes to stdout.
    unsafe {
        {
            S a = S(7);
            S b = move a;
            printf(c"after move: live=%d moves=%d moved_from=%d b=%d\n", live,
                   move_ctors, moved_from_dtors, b.id);
        }
        printf(c"after scope: live=%d moved_from=%d\n", live, moved_from_dtors);
        if live != 0 { puts(c"leak"); return 1; }
        if move_ctors != 1 { puts(c"move ctor count"); return 2; }
        if moved_from_dtors != 1 { puts(c"source not destructed normally"); return 3; }
        {
            S x = S(1);
            take(move x);
        }
        printf(c"param: live=%d saw42=%d\n", live, saw_42);
        if live != 0 { puts(c"param leak"); return 4; }
        if saw_42 != 1 { puts(c"move param is not a reference"); return 5; }
        puts(c"ok");
        return 0;
    }
}
