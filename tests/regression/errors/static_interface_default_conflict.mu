unit static_interface_default_conflict;

interface I1 {
    static int make() { return 5; }
}

interface I2 {
    static int make() { return 6; }
}

struct S : I1, I2 { byte _; }

int main() { return S.make(); }
