unit const_class_public_mutable_field;

const class E : Exception {
public:
    int x;

    E() { x = 0; }
}

int main() {
    throw new E();
    return 0;
}
