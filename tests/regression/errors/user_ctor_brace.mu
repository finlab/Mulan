unit user_ctor_brace;
struct S { int x; S(int v) { x = v; } }
int main() { S s = {1}; return s.x; }
