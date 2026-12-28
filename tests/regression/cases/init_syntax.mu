unit init_syntax;

use cstd.stdio;

type IntPtr = int*;

enum Color { Red = 4, Green }

struct Data {
    const int a = 7;
    int b;
}

struct Pair { int x; int y; }

struct WithUnion {
    union {
        int i;
        float f;
    };
    int tag;
}

int main() {
    int z = int();
    double dz = double();
    Color c = Color();
    Data d0 = {};
    Data d1 = {b = 2, a = 9};
    Pair p0 = {};
    Pair p1 = {y = 5, x = 3};
    Pair p2 = Pair(y = 6, x = 4);
    WithUnion u1 = {f = 1.0, tag = 8};
    WithUnion u2 = {i = 9, tag = 10};
    int[5] arr = [1, 2];
    byte[4] by = [65..69];
    int[4] rng = [-2..2];
    int[4] desc = [5..1];
    int[2][3] m = [[1, 2], [3]];
    int[] dyn = [4..6];
    int[] empty = [];
    String s = String();
    String e = "";
    IntPtr q = IntPtr();
    int dz_zero = if dz == 0.0 { 1 } else { 0 };
    int s_empty = if s.length() == 0 { 1 } else { 0 };
    int e_empty = if e == "" { 1 } else { 0 };
    int q_null = if q == null { 1 } else { 0 };
    // SAFETY: writes to stdout through C stdio.
    unsafe {
        printf(c"%d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n",
               z, dz_zero, c, d0.a, d1.a, d1.b, p0.x, p1.x, p1.y,
               p2.x, p2.y, u1.tag, u2.tag, arr[1], arr[4], by[3] as int, rng[3] as int,
               desc[2], m[1][1] + m[0][2]);
        printf(c"%d %d %d %d %d %d\n", rng[0] as int, dyn[1], empty.length() as int,
               s_empty, e_empty, q_null);
    }
    return 0;
}
