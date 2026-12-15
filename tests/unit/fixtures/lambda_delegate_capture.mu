int inc(int x) {
    return x + 1;
}

int apply(delegate (int) => int f, int x) {
    return f(x);
}

int main() {
    delegate (int) => int d = inc;
    auto g = lambda [d](int x) => d(x) + 1;
    return apply(g, 2) - 4;
}
