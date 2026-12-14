unit issue280_variant_default_missing;

class C {
public:
    int v;
    C(int x) { v = x; }
}

variant V { A C; B; }

int main() {
    V v = V();
    return 0;
}
