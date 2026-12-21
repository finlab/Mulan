unit generic_struct_iface;

use cstd.stdio;

interface IShow<T> { T get(); }

struct Box<T> : IShow<T> {
    T v;
    Box() { }
    T get() { return v; }
}

interface IVal {
    int val();
    int twice() { return val() * 2; }
}

struct G<T> : IVal {
    T v;
    G() { }
    int val() { return 1; }
}

interface IIndex<T> {
    isize length();
    T operator[](Self c, isize i);
}

struct Row<T> : IIndex<T> {
    T[] d;
    Row() { }
    isize length() { return d.length(); }
    T operator[](isize i) { return d[i]; }
}

int total<T>(T c) where T: IIndex<int> {
    int s = 0;
    for i in 0..c.length() { s += c[i]; }
    return s;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Box<int> b = Box<int>();
        b.v = 5;
        if b.get() != 5 { puts(c"generic iface"); return 1; }

        G<int> g = G<int>();
        if g.twice() != 2 { puts(c"default"); return 2; }

        Row<int> r = Row<int>();
        r.d = new int[3];
        r.d[0] = 1;
        r.d[1] = 2;
        r.d[2] = 3;
        if total(r) != 6 { puts(c"index constraint"); return 3; }

        puts(c"generic struct iface ok");
    }
    return 0;
}
