unit issue280_variant_default_args;

struct S { int x; }
variant V { A S; B; }

int main() {
    V v = V(1);
    return 0;
}
