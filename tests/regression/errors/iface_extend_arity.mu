unit iface_extend_arity;

interface IBox<T> {
    T get() const;
}

extend IBox<T, U> {
    int size() const { return 0; }
}

int main() { return 0; }
