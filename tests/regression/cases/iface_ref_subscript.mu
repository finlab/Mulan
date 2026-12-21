unit iface_ref_subscript;

use cstd.stdio;

interface IMutable<T> {
    isize length();
    ref T operator[](Self c, isize i);
}

struct Buf : IMutable<int> {
    int[] d;

    isize length() { return d.length(); }
    ref int operator[](isize i) { return d[i]; }
}

void fill<T>(T c, int v) where T: IMutable<int> {
    for i in 0..c.length() {
        c[i] = v;
    }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Buf b = {};
        b.d = new int[3];
        fill<Buf>(b, 7);
        if b.d[0] != 7 or b.d[2] != 7 { puts(c"ref subscript write failed"); return 1; }

        puts(c"iface ref subscript ok");
    }
    return 0;
}