unit type_arg_elements_generic_type;

// Unconstrained generic types still reject `Elements<T>`; `T*` alone would be a legal
// pointer type, so only the implicit storable requirement rejects this instance.
struct Holder<T> { T* ptr; }

void take(Holder<Elements<int>> h) { }

int main() { return 0; }
