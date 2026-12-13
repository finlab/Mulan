unit array_rows;

use cstd.stdio;
use std.mem;

unsafe int live;

nocopy nomove struct Dot {
    int x;
    Dot() {
        x = 3;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }
    ~Dot() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }
}

// Element construction and destruction run once per static leaf; handles drop at scope exit.
int leaf_cycle() {
    int code = 0;
    // SAFETY: the test driver owns this counter.
    unsafe {
        live = 0;
        Dot[][2] dots = new Dot[2][2];
        if live != 4 {
            code = 11;
        } else if dots[1][1].x != 3 {
            code = 12;
        }
    }
    return code;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        // Static rectangle: outermost bracket first, `grid[i]` is an `int[4]` row.
        int[2][4] grid = {{1, 2, 3, 4}, {5, 6, 7, 8}};
        int[4]* first_row = grid as int[4]*;
        if first_row[0][3] != 4 { puts(c"row cast"); return 1; }
        int* flat = grid as int*;
        if flat[5] != 6 { puts(c"flat cast"); return 2; }
        int[2][4]* whole = &grid;
        if (*whole)[1][0] != 5 { puts(c"whole pointer"); return 3; }
        int[4] copied = {};
        copy_static(copied, grid[1]);
        if copied[0] != 5 or copied[3] != 8 { puts(c"static copy"); return 16; }

        // RC rows with a static width: `int[][4]` holds `int[4]` elements.
        isize rows = 3;
        int[][4] g = new int[rows][4];
        if g.length() != 3 { puts(c"rows len"); return 4; }
        g[1][2] = 7;
        if g[1][2] != 7 { puts(c"rows write"); return 5; }
        if g[0][0] != 0 { puts(c"rows zero"); return 6; }
        int[4]* second = &g[1];
        if second[0][2] != 7 { puts(c"rows address"); return 7; }
        int sum = 0;
        for ref row in g {
            sum += row[2];
        }
        if sum != 7 { puts(c"rows ref iter"); return 8; }
        int[][4] shared_rows = g;
        shared_rows[0][0] = 4;
        if g[0][0] != 4 { puts(c"rows share"); return 9; }
        int[][4] empty = {};
        if empty.length() != 0 { puts(c"rows empty"); return 10; }

        // Element construction and destruction run once per static leaf.
        int leaf_code = leaf_cycle();
        if leaf_code != 0 { puts(c"rows leaf ctor"); return leaf_code; }
        if live != 0 { puts(c"rows leaf dtor"); return 13; }

        // Raw memory for a static array object comes from `std.mem`.
        int[2][4]* p = alloc_object<int[2][4]>();
        (*p)[1][2] = 9;
        if (*p)[1][2] != 9 { puts(c"alloc object"); return 14; }
        if sizeof(int[2][4]) != 32 { puts(c"object size"); return 15; }
        free_object<int[2][4]>(p);

        puts(c"array rows ok");
    }
    return 0;
}
