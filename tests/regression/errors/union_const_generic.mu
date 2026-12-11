unit union_const_generic;
union Slot<T> { T value; }
int main() { Slot<const int> s = {}; return 0; }
