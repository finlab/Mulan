struct S {
    int v;
}

int may_throw() {
    return 0;
}

void f(ref S b) {
    S x = move b;
    try {
        int y = may_throw();
        b = S(x.v + y);
    } catch (IndexException e) {
        b = S(x.v);
    }
    b = S(b.v + 1);
}

int main() {
    S s = S(1);
    f(s);
    return s.v - 2;
}
