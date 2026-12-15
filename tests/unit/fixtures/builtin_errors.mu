int main() {
    int stage = 0;
    try {
        throw ArithmeticError();
    } catch (ArithmeticError e) {
        stage = 1;
    } catch (Error e) {
        return 9;
    }
    if stage != 1 { return 1; }

    try {
        throw OutOfMemoryError();
    } catch (Error e) {
        stage = 2;
    }
    if stage != 2 { return 2; }

    try {
        throw ThreadStartError();
    } catch (ThreadStartError e) {
        stage = 3;
    }
    if stage != 3 { return 3; }

    try {
        int[1] a = [0];
        int x = a[5];
        stage = x;
    } catch (IndexError e) {
        stage = 4;
    }
    if stage != 4 { return 4; }
    return 0;
}
