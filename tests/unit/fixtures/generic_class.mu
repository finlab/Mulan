class Box<T> {
    T v;

    Box(T x) { v = x; }
    T get() const { return v; }
    void set(T x) { v = x; }
}

T max<T>(T a, T b) {
    return if a > b { a } else { b };
}

int main() {
    Box<int> b = Box<int>(5);
    b.set(7);
    Box<long> l = Box<long>(9L);
    int m = max<int>(3, 4);
    return b.get() + (l.get() as int) + m - 20;
}
