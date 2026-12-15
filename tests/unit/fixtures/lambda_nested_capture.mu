int compute() {
    int base = 1;
    auto outer = lambda [ref base](int x) => base + x;
    auto inner = lambda [outer](int x) => outer(x) * 2;
    base = 2;
    return inner(3);
}

int main() {
    return compute() - 10;
}
