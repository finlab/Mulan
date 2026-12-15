int apply(delegate (int) => int f, int x) {
    return f(x);
}

int main() {
    int base = 10;
    auto add = lambda [base](int x) => x + base;
    return apply(add, 5) - 15;
}
