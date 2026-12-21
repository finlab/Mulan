unit generic_method_overload_duplicate;

struct Holder {
    int pick<U>(U value) where U: is_value(U) { return 1; }
    int pick<U>(U value) where U: is_reference(U) { return 2; }
    int pick<U>(U value) where U: is_reference(U) { return 3; }
}

int main() { return 0; }
