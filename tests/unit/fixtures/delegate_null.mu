int apply(delegate (int) => int f, int x) {
    return f(x);
}

int main() {
    delegate (int) => int d = null;
    try {
        int x = apply(d, 1);
        return 1;
    } catch (NullReferenceException e) {
        return 0;
    }
}
