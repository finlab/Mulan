interface Base {
    int get() const;
    int twice() const { return get() * 2; }
}

class Box : Base {
    int v;

    Box(int x) { v = x; }
    int get() const { return v; }
}

int apply(Base b) {
    return b.twice();
}

int main() {
    Box b = new Box(4);
    return apply(b) - 8;
}

