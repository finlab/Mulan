interface I {
    int get() const;
}

const class MyError : Error {
    private int v;
    MyError(int x) { v = x; }
}

const class Box : I, Exception {
    private int v;
    Box(int x) { v = x; }
    int get() const { return v; }
}

int main() {
    int r = 0;
    try {
        throw new MyError(1);
    } catch (Error e) {
        r = r + 1;
    }
    try {
        throw new Box(7);
    } catch (I e) {
        r = r + e.get();
    }
    try {
        int[1] a = [0];
        int x = a[3];
    } catch (Error e) {
        r = r + 2;
    }
    return r - 10;
}

