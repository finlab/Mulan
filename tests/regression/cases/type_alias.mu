// type_alias.mu — type alias `type A = B;` (transparent alias, no new type)
unit type_alias;

use cstd.stdio;

struct Point {
    int x, y;
}

type int32 = int;
type IntPtr = int*;
type IntArr = int[];
type P = Point;
type PP = P;
type Vec3 = int[3];

struct Box {
    P p;
    int32 n;
    Vec3 v;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio; pointers refer to live locals.
    unsafe {
        Box b = {{1, 2}, 3, [4, 5, 6]};
        if b.p.x == 1 and b.p.y == 2 and b.n == 3 and b.v[2] == 6 {
            puts(c"struct ok");
        }

        PP q = {7, 8};
        if q.x == 7 and q.y == 8 {
            puts(c"alias-of-alias ok");
        }

        IntArr xs = new int[3];
        xs[0] = 10;
        IntPtr p = &xs[0];
        if *p == 10 {
            puts(c"ptr ok");
        }

        if sizeof(P) == sizeof(Point) {
            puts(c"sizeof ok");
        }
        if sizeof(int32) == 4 {
            puts(c"width ok");
        }
        if xs.length() == 3 {
            puts(c"slice ok");
        }

        const int32 k = 5;
        if k == 5 {
            puts(c"const ok");
        }

        P[] arr = new P[2];
        arr[0] = q;
        if arr[0].y == 8 {
            puts(c"array elem ok");
        }

        Vec3 v3 = [9, 8, 7];
        if v3[1] == 8 {
            puts(c"fixed array ok");
        }
    }
    return 0;
}
