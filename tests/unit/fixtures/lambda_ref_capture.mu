int apply(delegate (int) => int f, int x) {
    return f(x);
}

int main() {
    int value = 1;
    auto f = lambda [ref value](int x) => x + value;
    value = 5;
    return apply(f, 3) - 8;
}
