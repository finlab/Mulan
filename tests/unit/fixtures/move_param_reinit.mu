struct S {
    int v;
}

void take(move S b) {
    S x = move b;
    x.v = x.v;
}

int main() {
    S a = S(1);
    take(move a);
    a = S(2);
    return a.v - 2;
}
