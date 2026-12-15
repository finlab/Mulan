int apply((int) => int f, int x) {
    return f(x);
}

int main() {
    auto twice = lambda (int x) => {
        int y = x * 2;
        return y;
    };
    return apply(twice, 3) - 6;
}
