unit const_class_mutate_ref;

const class E : Exception {
private:
    int x;

public:
    E() { x = 0; }
    void absorb(ref E other) const { other.x = x + 1; }
}

int main() {
    return 0;
}
