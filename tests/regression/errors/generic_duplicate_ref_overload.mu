unit generic_duplicate_ref_overload;

class Box<T> {
    T v;
    int get(ref T x) const { return 1; }
    int get(ref T x) { return 2; }
}

int main() {
    Box<int> b = Box<int>();
    return 0;
}
