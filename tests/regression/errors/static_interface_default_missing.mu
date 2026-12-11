unit static_interface_default_missing;

interface I {
    static int make();
}

struct S : I { byte _; }

int main() { return S.make(); }
