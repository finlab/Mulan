unit anon_union_layout_packed;
align(16) struct A { int x; }
struct S { packed union { A a; int i; }; }
int main() { S s = {}; return 0; }
