unit forin_index;

use cstd.stdio;

// index form: length() -> isize + a member operator[](isize)
struct Vec {
    int[4] data;
    isize n;
    isize length() { return n; }
    int operator[](isize i) { return data[i]; }
}

class List {
    int[4] data;
    isize n;
    List() { n = 0; }
    isize length() { return n; }
    int operator[](isize i) { return data[i]; }
}

Vec make() {
    Vec v = {};
    v.data[0] = 1;
    v.data[1] = 2;
    v.data[2] = 3;
    v.n = 3;
    return v;
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        Vec v = {};
        v.data[0] = 10;
        v.data[1] = 11;
        v.data[2] = 12;
        v.n = 3;

        int sum = 0;
        for x in v { sum += x; }
        if sum != 33 { puts(c"struct sum failed"); return 1; }

        int weighted = 0;
        for i, x in v { weighted += (i as int) * x; }
        if weighted != 35 { puts(c"struct index failed"); return 1; }

        List l = new List();
        l.data[0] = 1;
        l.data[1] = 2;
        l.data[2] = 3;
        l.data[3] = 4;
        l.n = 4;

        int s2 = 0;
        for x in l { s2 += x; }
        if s2 != 10 { puts(c"class sum failed"); return 1; }

        int s3 = 0;
        for i, x in l { s3 += i as int; }
        if s3 != 6 { puts(c"class index failed"); return 1; }

        // i for builtins: real index for arrays, offset from lo for ranges
        int[3] a = {5, 6, 7};
        int bi = 0;
        for i in 0..a.length() { bi += (i as int) * a[i]; }
        if bi != 20 { puts(c"array index failed"); return 1; }

        // writing through an index into a static array
        for i in 0..a.length() { a[i] += i as int; }
        if a[0] != 5 or a[1] != 7 or a[2] != 9 { puts(c"array ref index failed"); return 1; }

        int ri = 0;
        for i, x in 10..13 { ri += (i as int) + x; }
        if ri != 36 { puts(c"range index failed"); return 1; }

        // empty container: zero iterations
        Vec e = {};
        int c = 0;
        for i, x in e { c += 1; }
        if c != 0 { puts(c"empty failed"); return 1; }

        // container value evaluated once
        Vec tmp = make();
        int t = 0;
        for x in tmp { t += x; }
        if t != 6 { puts(c"temp failed"); return 1; }

        puts(c"forin index ok");
    }
    return 0;
}
