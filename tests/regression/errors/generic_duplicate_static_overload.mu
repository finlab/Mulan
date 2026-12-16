unit generic_duplicate_static_overload;

class Box<T> {
    static int get(T x) { return 1; }
    static int get(T y) { return 2; }
}

int main() {
    Box<int> b = Box<int>();
    return 0;
}
