unit type_alias_recursive_unused;

type A<T> = A<T>;

int main() { return 0; }
