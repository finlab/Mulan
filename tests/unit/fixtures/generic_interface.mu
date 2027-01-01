interface Getter<T> {
    T get();
}

class IntBox : Getter<int> {
    int value;

    IntBox(int v) {
        this.value = v;
    }

    int get() {
        return this.value;
    }
}

int read(Getter<int> g) {
    return g.get();
}

int main() {
    IntBox b = new IntBox(9);
    Getter<int> g = b;
    return read(g) - 9;
}
