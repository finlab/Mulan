unit issue281_nested_missing;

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
        Outer.B: 0;
    };
}

int main() {
    return f(Outer.A(Inner.Y));
}
