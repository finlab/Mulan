unit anon_union_method_conflict_generic;
struct S<T> {
    union { T x; };
    int x() const { return 1; }
}
int main() { S<int> s = {}; return 0; }
