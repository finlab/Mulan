unit const_class_ref_arg;

const class E : Exception {
private:
    int x;

    static void set(ref int slot, int value) {
        slot = value;
    }

public:
    E() { x = 0; }
    void absorb(ref E other) const { E.set(other.x, 1); }
}

int main() {
    return 0;
}
