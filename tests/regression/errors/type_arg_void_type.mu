unit type_arg_void_type;

struct Holder<T> { T* ptr; }

void take(Holder<void> h) { }

int main() { return 0; }
