unit structs3;

use cstd.stdio;

struct Pt { int x, y; }
struct Box { int[3] v; }
struct Rec { Pt p; String name; int[3] nums; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Box b = {[1, 2, 3]};
        if b.v[0] == 1 and b.v[2] == 3 { puts(c"box init ok"); }

        Pt[2] ps = [{4, 5}, {6, 7}];
        if ps[1].x == 6 and ps[0].y == 5 { puts(c"array of struct ok"); }

        Rec r = {{8, 9}, "hi", [1, 2, 3]};
        if r.p.x == 8 and (r.name.at(0) as int) == 104 and r.nums[2] == 3 {
            puts(c"nested ok");
        }

        Rec q = Rec(p = Pt(10, 11), name = "yo", nums = [4, 5, 6]);
        if q.p.y == 11 and (q.name.at(1) as int) == 111 and q.nums[0] == 4 {
            puts(c"named nested ok");
        }
    }
    return 0;
}
