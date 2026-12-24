unit throwable_not_const;

class E : Exception {
    E() { }
}

int main() {
    throw new E();
    return 0;
}
