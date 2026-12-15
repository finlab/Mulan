unit const_class_public_nonconst_method;

const class E : Error {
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
