unit implicit_ambiguous;
struct S { int v; implicit S(int x) { v = x; } implicit S(long x) { v = x as int; } }
int main() { byte b = 2; S s = b; return s.v; }
