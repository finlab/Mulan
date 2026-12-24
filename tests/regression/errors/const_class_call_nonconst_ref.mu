unit const_class_call_nonconst_ref;

const class E : Exception {
private:
    int x;

    void bump() { x += 1; }

public:
    E() { x = 0; }
    void absorb(ref E other) const { other.bump(); }
}

int main() {
    return 0;
}
