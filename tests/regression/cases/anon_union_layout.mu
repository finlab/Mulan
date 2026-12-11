// anon_union_layout.mu — packed / align(N) on anonymous unions, including generic instances
unit anon_union_layout;

struct P {
    packed union {
        byte b;
        int i;
    };
    byte tail;
}

struct A {
    align(8) union {
        int i;
    };
    byte tail;
}

struct G<N: isize> {
    align(N) union {
        byte[N] raw;
        int i;
    };
    byte tail;
}

union U {
    packed union {
        byte b;
        int i;
    };
    long wide;
}

int main() {
    if sizeof(P) as int != 5 { return 1; }
    if offsetof(P, tail) as int != 4 { return 2; }
    if sizeof(A) as int != 16 { return 3; }
    if alignof(A) as int != 8 { return 4; }
    if offsetof(A, tail) as int != 8 { return 5; }
    if sizeof(G<16>) as int != 32 { return 6; }
    if alignof(G<16>) as int != 16 { return 7; }
    if sizeof(U) as int != 8 { return 8; }

    P p = {};
    p.i = 5;
    if p.i != 5 { return 9; }

    A a = {};
    a.i = 3;
    if a.i != 3 { return 10; }

    G<16> g = {};
    g.i = 4;
    if g.i != 4 { return 11; }

    return 0;
}
