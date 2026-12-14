unit issue281_nested_variant;

variant Inner {
    X int;
    Y;
}

variant Outer {
    A Inner;
    B;
}

int f(Outer o) {
    return match o {
        Outer.A(Inner.X(x)): x;
        Outer.A(Inner.Y): 0;
        Outer.B: 0;
    };
}

int main() {
    if f(Outer.A(Inner.X(3))) != 3 { return 1; }
    if f(Outer.A(Inner.Y)) != 0 { return 2; }
    if f(Outer.B) != 0 { return 3; }
    return 0;
}
