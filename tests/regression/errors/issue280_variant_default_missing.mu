unit issue280_variant_default_missing;

struct NoDefault {
    int v;
    NoDefault(int x) { v = x; }
}

variant V { A NoDefault; B; }

int main() {
    V v = V();
    return 0;
}
