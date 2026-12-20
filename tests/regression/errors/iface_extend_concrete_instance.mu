unit iface_extend_concrete_instance;

interface IBox<T> {
    T get() const;
}

struct IntBox : IBox<int> {
    public int v;
    public int get() const { return v; }
}

extend IBox<int> {
    int size() const { return 1; }
}

int main() { return 0; }
