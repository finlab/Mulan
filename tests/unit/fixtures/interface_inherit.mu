interface Named {
    int id() const;
}

interface NamedBox : Named {
    int size() const;
}

class Box : NamedBox {
    int v;

    Box(int x) { v = x; }
    int id() const { return v; }
    int size() const { return 1; }
}

int apply(Named n) {
    return n.id();
}

int main() {
    Box b = new Box(4);
    return apply(b) - 4;
}

