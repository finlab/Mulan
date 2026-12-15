unit issue281_guarded_variant;

use cstd.stdio;

variant Inner {
    X int;
    Y;
}

variant Outer {
    A Inner;
    B;
}

variant L3 {
    Z int;
    W;
}

variant L2 {
    Y L3;
    V;
}

variant L1 {
    X L2;
    U;
}

int guarded_nested(Outer o, bool allow) {
    return match o {
        Outer.A(Inner.X(x)) if allow and x > 0: x;
        Outer.A(Inner.X(x)): x + 100;
        Outer.A(Inner.Y): 0;
        Outer.B: 1;
    };
}

int guarded_deep(L1 v) {
    return match v {
        L1.X(L2.Y(L3.Z(n))) if n > 5: n;
        L1.X(L2.Y(L3.Z(n))): n + 10;
        L1.X(L2.Y(L3.W)): 1;
        L1.X(L2.V): 2;
        L1.U: 3;
    };
}

int guarded_ref(Outer o, bool bump) {
    match o {
        Outer.A(Inner.X(ref x)) if bump: { x = x + 5; }
        Outer.A(Inner.X(ref x)): { x = x + 1; }
        Outer.A(Inner.Y): { }
        Outer.B: { }
    }
    return match o {
        Outer.A(Inner.X(v)): v;
        Outer.A(Inner.Y): -1;
        Outer.B: -2;
    };
}

int unguarded_ref(L1 v) {
    match v {
        L1.X(L2.Y(L3.Z(ref n))): { n = n + 4; }
        L1.X(L2.Y(L3.W)): { }
        L1.X(L2.V): { }
        L1.U: { }
    }
    return match v {
        L1.X(L2.Y(L3.Z(n))): n;
        L1.X(L2.Y(L3.W)): -1;
        L1.X(L2.V): -2;
        L1.U: -3;
    };
}

int main() {
    if guarded_nested(Outer.A(Inner.X(3)), true) != 3 { return 1; }
    if guarded_nested(Outer.A(Inner.X(3)), false) != 103 { return 2; }
    if guarded_nested(Outer.A(Inner.Y), true) != 0 { return 3; }
    if guarded_nested(Outer.B, true) != 1 { return 4; }
    if guarded_deep(L1.X(L2.Y(L3.Z(7)))) != 7 { return 5; }
    if guarded_deep(L1.X(L2.Y(L3.Z(2)))) != 12 { return 6; }
    if guarded_deep(L1.X(L2.Y(L3.W))) != 1 { return 7; }
    if guarded_deep(L1.X(L2.V)) != 2 { return 8; }
    if guarded_deep(L1.U) != 3 { return 9; }
    if guarded_ref(Outer.A(Inner.X(2)), true) != 7 { return 10; }
    if guarded_ref(Outer.A(Inner.X(2)), false) != 3 { return 11; }
    if guarded_ref(Outer.A(Inner.Y), true) != -1 { return 12; }
    if guarded_ref(Outer.B, false) != -2 { return 13; }
    if unguarded_ref(L1.X(L2.Y(L3.Z(5)))) != 9 { return 14; }
    if unguarded_ref(L1.X(L2.Y(L3.W))) != -1 { return 15; }
    if unguarded_ref(L1.U) != -3 { return 16; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { puts(c"guarded variant ok"); }
    return 0;
}
