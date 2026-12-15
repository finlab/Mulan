unit implicit_assignment;
struct S { int v; S(int x) { v = x; } }
struct T { int v; implicit T(S s) { v = s.v; } }
int main() { S s = S(1); T t = T(S(2)); t = s; return t.v; }
