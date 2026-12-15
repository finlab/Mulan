unit advanced;

use cstd.stdio;

struct Box { int[3] v; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        int[] s = [1, 2, 3];
        for ref v in s { v *= 3; }
        if s[0] == 3 and s[2] == 9 { puts(c"dynarray ref ok"); }

        Box box = {};
        box.v[0] = 7;
        if box.v[0] == 7 { puts(c"struct array field ok"); }

        int c = 0;
        for i in 0..3 {
            for j in 0..3 {
                if j == 1 { continue; }
                if i == 2 { break; }
                c += 1;
            }
        }
        if c == 4 { puts(c"nested loop ok"); }

        int big = 300;
        byte small = big as byte;
        if small == 44 { puts(c"trunc ok"); }

        int[3] arr = [1, 2, 3];
        int* p0 = &arr[0];
        int* p2 = &arr[2];
        isize d = p2 - p0;
        if d == 2 { puts(c"ptr diff ok"); }

        String s2 = "a\tb";
        if s2.length() == 3 and s2.at(1) == (9 as byte) { puts(c"escape ok"); }

        int x = 1;
        if true {
            int x = 2;
            if x == 2 { puts(c"shadow ok"); }
        }
        if x == 1 { puts(c"outer ok"); }
    }
    return 0;
}