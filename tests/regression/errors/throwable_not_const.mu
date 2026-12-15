unit throwable_not_const;

class E : Error {
    E() { }
}

int main() {
    throw new E();
    return 0;
}
