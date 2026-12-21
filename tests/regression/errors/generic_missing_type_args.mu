unit generic_missing_type_args;

class Box<T> {
public:
    T v;
    Box(T x) { v = x; }
}

int main() {
    Box b = new Box(3);
    return 0;
}
