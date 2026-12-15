unit class_stress1;

use cstd.stdio;

interface I {
    int a();
    int b() { return a() + 1; }
    int c() { return b() + 1; }
}

class K : I {
    int seed;
    K(int s) { seed = s; }
    ~K() { }
    int a() { return seed; }
}

class Holder {
    K k;
    Holder(K x) { k = x; }
    ~Holder() { k = null; }
    int val() { return k.a(); }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        K k = new K(10);
        if k.c() != 12 { puts(c"default chain fail"); return 1; }
        I i = k;
        if i.c() != 12 { puts(c"iface default chain fail"); return 1; }
        Holder h = new Holder(k);
        k = null;
        if h.val() != 10 { puts(c"holder fail"); return 1; }
        h = null;

        K outer = new K(1);
        {
            K inner = new K(2);
            if inner.a() != 2 { puts(c"inner fail"); return 1; }
        }
        if outer.a() != 1 { puts(c"shadow fail"); return 1; }

        I[2] arr = [];
        arr[0] = new K(5);
        arr[1] = new K(6);
        int sum = 0;
        for i in 0..2 { sum += arr[i].a(); }
        if sum != 11 { puts(c"for-in class array fail"); return 1; }
        outer = null;
        puts(c"stress1 ok");
    }
    return 0;
}