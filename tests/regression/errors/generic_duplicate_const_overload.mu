unit generic_duplicate_const_overload;

class Box<T> {
    T v;
    int get() const { return 1; }
    int get() { return 2; }
}

int main() {
    Box<int> b = Box<int>();
    return 0;
}
