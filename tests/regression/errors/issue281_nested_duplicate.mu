unit issue281_nested_duplicate;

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
        Outer.A(Inner.X(_)): 0;
        Outer.B: 0;
    };
}

int main() {
    return f(Outer.B);
}
