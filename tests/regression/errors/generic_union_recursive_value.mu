unit generic_union_recursive_value;
union Bad<T> { Bad<T> nested; int x; }
int main() { Bad<int> b = {}; return 0; }
