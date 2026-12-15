class C {
    int v;

    C(int x) {
        this.v = x;
    }

    int get() {
        return this.v;
    }
}

int apply(delegate (int) => int f, int x) {
    return f(x);
}

int main() {
    C c = new C(7);
    auto f = lambda [c](int x) => c.get() + x;
    return apply(f, 1) - 8;
}
