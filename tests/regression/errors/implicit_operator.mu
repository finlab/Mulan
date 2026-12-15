unit implicit_operator;
struct S { int x; } struct T { int x; implicit T(S s) { x = s.x; } }
int main() { S s = {1}; T t = S(2); bool b = s == t; return 0; }
