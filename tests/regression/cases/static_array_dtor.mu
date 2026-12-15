unit static_array_dtor;

use cstd.stdio;

unsafe int live;

nocopy nomove struct S {
    int x;
    S() {
        x = 7;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }
    ~S() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }
}

struct Holder { S[2] rows; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        {
            S[2] a = [];
            if a[0].x != 7 or a[1].x != 7 { puts(c"array ctor"); return 1; }
            if live != 2 { puts(c"array live"); return 2; }
            S[2][2] grid = [];
            if grid[1][1].x != 7 { puts(c"grid ctor"); return 3; }
            if live != 6 { puts(c"grid live"); return 4; }
        }
        if live != 0 { puts(c"array dtor"); return 5; }
        {
            Holder h = {};
            if h.rows[1].x != 7 { puts(c"field ctor"); return 6; }
            if live != 2 { puts(c"field live"); return 7; }
        }
        if live != 0 { puts(c"field dtor"); return 8; }
        puts(c"static array dtor ok");
    }
    return 0;
}
