unit const_class_static_mutate;

const class E : Exception {
private:
    int x;

public:
    E() { x = 0; }
    int get() const { return x; }
    static void zap(ref E other) { other.x = 0; }
}

int main() {
    return 0;
}
