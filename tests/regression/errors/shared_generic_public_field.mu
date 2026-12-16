unit shared_generic_public_field;

shared class Cell<T> {
public:
    T value;
    Cell(T v) { value = v; }
}

int main() {
    Cell<int> c = new Cell<int>(1);
    return 0;
}
