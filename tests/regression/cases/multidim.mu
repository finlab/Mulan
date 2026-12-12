unit multidim;

use cstd.stdio;

unsafe int live;

class C {
    int v;
    C(int x) {
        v = x;
        // SAFETY: the test driver owns this counter.
        unsafe { live += 1; }
    }
    ~C() {
        // SAFETY: the test driver owns this counter.
        unsafe { live -= 1; }
    }
    int get() { return v; }
}

struct S { int[] b; }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        // Static rectangle with C row-major layout; the outermost bracket comes first.
        int[2][3] a = {{1, 2, 3}, {4, 5, 6}};
        if sizeof(a) / sizeof(a[0][0]) != 6 { puts(c"static sizeof"); return 1; }
        if sizeof(a[0][0]) != 4 { puts(c"static element"); return 2; }
        if a[0][1] != 2 { puts(c"static idx 0,1"); return 3; }
        a[1][2] = 9;
        if a[1][2] != 9 { puts(c"static write"); return 4; }
        int* flat = a as int*;
        if flat[2] != 3 { puts(c"static flat"); return 5; }
        flat[2] = 33;
        if a[0][2] != 33 { puts(c"static flat write"); return 6; }
        if sizeof(int[2][3]) != 24 { puts(c"static type sizeof"); return 7; }
        int[3]* row = a as int[3]*;
        if row[1][2] != 9 { puts(c"row pointer"); return 36; }

        int[2][2][2] c3 = {};
        c3[1][0][1] = 9;
        if c3[1][0][1] != 9 { puts(c"static 3d"); return 8; }
        if sizeof(c3[0][0]) / sizeof(c3[0][0][0]) != 2 { puts(c"static 3d dim"); return 9; }

        // Dynamic rows with a static row width: the RC array holds `int[3]` rows.
        isize m = 2;
        int[][3] b = new int[m][3];
        if b.length() != 2 { puts(c"dyn dim0"); return 10; }
        if b[0].length() != 3 { puts(c"dyn dim1"); return 11; }
        if b[1][2] != 0 { puts(c"dyn zero"); return 12; }
        isize i2 = 1;
        isize j2 = 2;
        b[i2][j2] = 7;
        if b[1][2] != 7 { puts(c"dyn write"); return 13; }
        int[][3] b2 = b;
        b2[0][0] = 5;
        if b[0][0] != 5 { puts(c"dyn share"); return 15; }
        int[3] row_ptr_target = {};
        int[3]* rowp = &b[1];
        row_ptr_target[0] = rowp[0][2];
        if row_ptr_target[0] != 7 { puts(c"dyn row pointer"); return 14; }
        int sum = 0;
        for r in 0..2 {
            for c in 0..3 {
                sum += b[r][c];
            }
        }
        if sum != 12 { puts(c"dyn sum"); return 16; }
        for ref one in b {
            if one.length() != 3 { puts(c"dyn ref row"); return 37; }
        }

        // Three dimensions: one dynamic outer, two static inner.
        int[][2][2] d3 = new int[2][2][2];
        d3[1][1][1] = 7;
        if d3[1][1][1] != 7 { puts(c"dyn 3d"); return 17; }
        if d3[1].length() != 2 { puts(c"dyn 3d dim"); return 18; }
        if d3[1][1].length() != 2 { puts(c"dyn 3d inner dim"); return 19; }

        // Class references in a static rectangle: per-element RC.
        {
            C[2][2] cs = {};
            cs[0][1] = new C(1);
            cs[1][0] = new C(2);
            if live != 2 { puts(c"static ref elems"); return 20; }
            C[2][2] cs2 = {};
            for r in 0..2 { for c in 0..2 { cs2[r][c] = cs[r][c]; } }
            if live != 2 { puts(c"static ref copy"); return 21; }
            cs2[0][1] = new C(3);
            if live != 3 { puts(c"static ref assign"); return 22; }
            if cs[0][1].get() != 1 { puts(c"static ref old"); return 23; }
            if cs2[1][0].get() != 2 { puts(c"static ref shared"); return 24; }
        }
        if live != 0 { puts(c"static ref cleanup"); return 25; }

        // Class references in a dynamic rectangle.
        {
            C[][2] cs = new C[2][2];
            cs[0][1] = new C(4);
            if live != 1 { puts(c"dyn ref elem"); return 26; }
            C[][2] cs2 = cs;
            cs2[1][0] = new C(5);
            if live != 2 { puts(c"dyn ref assign"); return 27; }
            if cs[1][0].get() != 5 { puts(c"dyn ref shared"); return 28; }
        }
        if live != 0 { puts(c"dyn ref cleanup"); return 29; }

        // Struct with a dynamic-array field inside a static rectangle.
        {
            S[2][2] ss = {};
            ss[0][0].b = new int[2];
            ss[0][0].b[1] = 5;
            if ss[0][0].b[1] != 5 { puts(c"rect struct field"); return 30; }
            S[2][2] st = {};
            for r in 0..2 { for c in 0..2 { st[r][c] = ss[r][c]; } }
            if st[0][0].b[1] != 5 { puts(c"rect struct copy"); return 31; }
        }

        // Jagged arrays are library containers (`Vector<Vector<T>>`), not built in.

        puts(c"multidim ok");
    }
    return 0;
}
