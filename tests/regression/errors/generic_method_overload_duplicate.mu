unit generic_method_overload_duplicate;

// Type-parameter names do not distinguish generic method signatures (S06.3.R01).

struct Holder {
    byte _;
    X id<X>(X x) { return x; }
    Y id<Y>(Y y) { return y; }
}

int main() {
    return 0;
}
