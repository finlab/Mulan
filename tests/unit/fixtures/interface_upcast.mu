interface I {
    int id() const;
}

interface J : I {
    int size() const;
}

class Box : J {
    int v;

    Box(int x) { v = x; }
    int id() const { return v; }
    int size() const { return 1; }
}

int use_i(I i) {
    return i.id();
}

int main() {
    Box b = new Box(6);
    J j = b;
    I i = j;
    return use_i(i) - 6;
}

