const class E : Exception {
    private int v;

    E(int x) { v = x; }
    int get() const { return v; }
}

int g(int x) {
    try {
        if (x < 0) {
            throw new E(x);
        }
        return x;
    } catch (E e) {
        throw;
    }
}

int main() {
    try {
        g(-3);
    } catch (E e) {
        return e.get() + 3;
    }
    return 1;
}
