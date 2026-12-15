int apply((int) => int f, int x) {
    return f(x);
}

int main() {
    auto inc = lambda (int x) => x + 1;
    return apply(inc, 1) - 2 + apply(lambda (int y) => y * 2, 4) - 8;
}
