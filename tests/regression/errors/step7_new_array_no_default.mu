unit step7_new_array_no_default;

struct S {
    int v;
    S(int x) { v = x; }
}

int main() {
    S[] arr = new S[3];
    return 0;
}
