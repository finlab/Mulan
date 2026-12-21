unit contract_default_this;

use cstd.stdio;

interface IIndex<T> {
    isize length();
    T at(isize i);
    T operator[](Self c, isize i);
    T first() { return this[0]; }
    T last() { return this.at(this.length() - 1); }
}

struct Arr : IIndex<int> {
    int[4] d;
    isize n;
    Arr() {
        n = 3;
        d[0] = 7;
        d[1] = 8;
        d[2] = 9;
    }
    isize length() { return n; }
    int at(isize i) { return d[i]; }
    int operator[](isize i) { return d[i]; }
}

class Vec : IIndex<int> {
    int[4] d;
    isize n;
    Vec() {
        n = 3;
        d[0] = 7;
        d[1] = 8;
        d[2] = 9;
    }
    isize length() { return this.n; }
    int at(isize i) { return this.d[i]; }
    int operator[](isize i) { return this.d[i]; }
}

int ends<T>(T c) where T: IIndex<int> { return c.first() + c.last(); }

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Arr a = Arr();
        Vec v = new Vec();
        if a.first() != 7 or a.last() != 9 { printf(c"struct default failed\n"); return 1; }
        if v.first() != 7 or v.last() != 9 { printf(c"class default failed\n"); return 2; }
        if ends<Arr>(a) != 16 { printf(c"struct generic failed\n"); return 3; }
        if ends<Vec>(v) != 16 { printf(c"class generic failed\n"); return 4; }
        printf(c"default this ok\n");
    }
    return 0;
}
