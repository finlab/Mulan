unit type_arg_elements_alias_generic;

struct Holder<T> { T* ptr; }

type H<T> = Holder<T>;

void take(H<Elements<int>> h) { }

int main() { return 0; }
