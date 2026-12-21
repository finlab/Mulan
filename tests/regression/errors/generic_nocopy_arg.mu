unit generic_nocopy_arg;

nocopy struct O {
    int v;
    O(int x) { v = x; }
    O(move O other) { v = other.v; other.v = -1; }
    ~O() { }
    void operator=(move O other) { v = other.v; other.v = -1; }
}

int read<T>(T value) { return value.v; }

int main() {
    O o = O(7);
    return read(o);
}
