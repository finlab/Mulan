class C {
    int v;

    C(int x) {
        this.v = x;
    }

    int apply() {
        auto f = lambda [this](int y) => this.v + y;
        return f(3);
    }
}

int main() {
    C c = new C(5);
    return c.apply() - 8;
}
