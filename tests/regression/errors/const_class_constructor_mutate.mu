unit const_class_constructor_mutate;

const class E : Exception {
private:
    int x;

public:
    E() { x = 0; }
    E(int v, ref E other) {
        other.x = v;
        x = v;
    }
}

int main() {
    return 0;
}
