unit anon_union_method_conflict;
struct S {
    union { int x; };
    int x() const { return 1; }
}
int main() { S s = {}; return 0; }
