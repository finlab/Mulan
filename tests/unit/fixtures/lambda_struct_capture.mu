struct Wrapper {
    delegate (int) => int f;
}

int compute() {
    int value = 1;
    Wrapper w = { lambda [ref value](int y) => value + y };
    value = 2;
    return w.f(3);
}

int main() {
    return compute() - 5;
}
