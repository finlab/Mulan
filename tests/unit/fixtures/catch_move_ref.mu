struct S {
    int v;
}

const class E : Exception {
    E() {}
}

int may_throw() {
    throw new E();
}

void f(ref S b) {
    S x = move b;
    try {
        int y = may_throw();
        b = S(x.v + y);
    } catch (Exception e) {
        b = S(x.v);
    }
    b = S(b.v + 1);
}

int main() {
    S s = S(1);
    f(s);
    return s.v - 2;
}
