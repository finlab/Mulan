unit const_class_public_nonconst_method;

const class E : Exception {
private:
    int x;

public:
    E() { x = 0; }
    void bump() { x += 1; }
}

int main() {
    throw new E();
    return 0;
}
