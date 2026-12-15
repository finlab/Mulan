unit implicit_chain;
struct S { int x; } struct T { int x; implicit T(S s) { x = s.x; } }
struct U { int x; implicit U(T t) { x = t.x; } }
int main() { S s = {1}; U u = s; return 0; }
