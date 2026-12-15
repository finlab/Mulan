unit named_ctor_missing;
struct S { int x; int y; S(int a, int b) { x = a; y = b; } }
int main() { S s = S(a = 1); return 0; }
