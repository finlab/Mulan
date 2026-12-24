int main() {
    int stage = 0;
    try {
        throw ArithmeticException();
    } catch (ArithmeticException e) {
        stage = 1;
    } catch (Exception e) {
        return 9;
    }
    if stage != 1 { return 1; }

    try {
        throw OutOfMemoryException();
    } catch (Exception e) {
        stage = 2;
    }
    if stage != 2 { return 2; }

    try {
        throw ThreadStartException();
    } catch (ThreadStartException e) {
        stage = 3;
    }
    if stage != 3 { return 3; }

    try {
        int[1] a = [0];
        int x = a[5];
        stage = x;
    } catch (IndexException e) {
        stage = 4;
    }
    if stage != 4 { return 4; }
    return 0;
}
