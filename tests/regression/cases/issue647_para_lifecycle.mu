unit issue647_para_lifecycle;

use cstd.stdio;

unsafe int ctor_count = 0;
unsafe int dtor_count = 0;
unsafe int move_count = 0;
unsafe int rlive = 0;

nocopy struct M {
    int id;
    M(int x) { id = x; // SAFETY: counters.
        unsafe { ctor_count += 1; } }
    M(move M o) { id = o.id; o.id = -1; // SAFETY: counters.
        unsafe { move_count += 1; ctor_count += 1; } }
    void operator=(move M o) { id = o.id; o.id = -1; // SAFETY: counters.
        unsafe { move_count += 1; } }
    ~M() { // SAFETY: counters.
        unsafe { dtor_count += 1; } }
}

class R {
    public int id;
    R(int x) { id = x; // SAFETY: counter.
        unsafe { rlive += 1; } }
    ~R() { // SAFETY: counter.
        unsafe { rlive -= 1; } }
}

int main() {
    {
        M[2] arr = para {
            { M(4) }
            { M(5) }
        };
        // SAFETY: stdout.
        unsafe { printf(c"arr0=%d arr1=%d\n", arr[0].id, arr[1].id); }
    }
    // SAFETY: stdout.
    unsafe { printf(c"M c=%d d=%d mv=%d\n", ctor_count, dtor_count, move_count); }

    {
        R[2] arr = para {
            { new R(4) }
            { new R(5) }
        };
        // SAFETY: stdout.
        unsafe { printf(c"R arr0=%d arr1=%d in=%d\n", arr[0].id, arr[1].id, rlive); }
    }
    // SAFETY: stdout.
    unsafe { printf(c"R out=%d\n", rlive); }
    return 0;
}
