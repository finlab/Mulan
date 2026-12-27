unit type_arg_elements_interface;

interface Getter<T> { T get() const; }

void take(Getter<Elements<int>> g) { }

int main() { return 0; }
