int compute(int start) {
    auto step = lambda [ref start](int by) => { start = start + by; return start; };
    return step(2);
}

int main() {
    return compute(1) - 3;
}
