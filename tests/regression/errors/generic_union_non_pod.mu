unit generic_union_non_pod;
union Slot<T> { T value; }
int main() { Slot<String> s = {}; return 0; }
