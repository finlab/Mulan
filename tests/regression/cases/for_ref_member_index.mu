unit for_ref_member_index;

use cstd.stdio;

struct Vec {
    int[3] data;
    int count;
    isize length() { return count; }
    ref int operator[](isize i) { return data[i]; }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Vec v = {{1, 2, 3}, 3};
        for ref x in v { x += 10; }
        if v.data[0] != 11 or v.data[1] != 12 or v.data[2] != 13 {
            puts(c"struct member ref failed");
            return 1;
        }

        Vec e = {{0, 0, 0}, 0};
        int runs = 0;
        for ref z in e { runs += 1; }
        if runs != 0 or e.data[0] != 0 {
            puts(c"empty member ref failed");
            return 1;
        }

        puts(c"for ref member index ok");
    }
    return 0;
}