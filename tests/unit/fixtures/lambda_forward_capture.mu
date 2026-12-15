int apply(delegate (int) => int f, int x) {
    return f(x);
}

int run(delegate (int) => int f) {
    return apply(f, 2);
}

int main() {
    int value = 1;
    auto g = lambda [ref value](int y) => value + y;
    return run(g) - 3;
}
