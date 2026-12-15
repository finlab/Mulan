unit generic_layout;

use cstd.stdio;

align(16) struct A<T> {
    T v;
    A() { }
}

// align(N) is evaluated per instance: N is a value parameter, not a literal (02 S02.6.R01.7).
align(N) struct VN<N: isize> {
    int v;
}

align(N) union UN<N: isize> {
    int v;
    byte b;
}

struct Anchor {
    int x;
    int y;
}

// sizeof/alignof are constant expressions usable in align(N).
align(sizeof(Anchor)) struct SA {
    int v;
}

align(sizeof(Anchor)) union UA {
    int v;
    byte b;
}

packed struct PK<T> {
    byte b;
    T v;
    PK() { }
}

nocopy struct NC<T> {
    T v;
    NC() { }
}

nomove struct NM<T> {
    T v;
    NM() { }
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        A<int> a = A<int>();
        a.v = 1;
        PK<int> p = PK<int>();
        p.b = 2;
        p.v = 3;
        NC<int> c = NC<int>();
        c.v = 4;
        NM<int> m = NM<int>();
        m.v = 5;

        if sizeof(A<int>) != 16 or alignof(A<int>) != 16 { puts(c"align"); return 1; }
        if sizeof(VN<8>) != 8 or alignof(VN<8>) != 8 { puts(c"value align 8"); return 10; }
        if sizeof(VN<16>) != 16 or alignof(VN<16>) != 16 {
            puts(c"value align 16");
            return 11;
        }
        if sizeof(UN<8>) != 8 or alignof(UN<8>) != 8 { puts(c"union value align"); return 12; }
        if sizeof(SA) != 8 or alignof(SA) != 8 { puts(c"sizeof align"); return 13; }
        if sizeof(UA) != 8 or alignof(UA) != 8 { puts(c"union sizeof align"); return 14; }
        if sizeof(PK<int>) != 5 { puts(c"packed"); return 2; }
        if a.v != 1 or p.b != 2 or p.v != 3 or c.v != 4 or m.v != 5 {
            puts(c"fields");
            return 3;
        }
        puts(c"generic layout ok");
    }
    return 0;
}