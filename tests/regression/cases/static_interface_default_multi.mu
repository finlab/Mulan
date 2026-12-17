unit static_interface_default_multi;

interface A {
    static int pick() { return 1; }
}

interface B {
    static int pick() { return 2; }
}

interface C : A, B {
    static int pick() { return 3; }
}

struct Resolved : C {
    byte _;
}

struct Override : A, B {
    byte _;
    static int pick() { return 4; }
}

int main() {
    return (Resolved.pick() - 3) + (Override.pick() - 4) +
           (C.pick() - 3) + (A.pick() - 1) + (B.pick() - 2);
}
