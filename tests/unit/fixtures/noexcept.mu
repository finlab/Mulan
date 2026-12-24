const class E : Exception {
    private int x;
    E() { x = 0; }
}

int f() noexcept {
    return 3;
}

int g() {
    try {
        throw new E();
    } catch (E e) {
        return 1;
    }
}

int main() {
    return f() - 3 + g() - 1;
}

