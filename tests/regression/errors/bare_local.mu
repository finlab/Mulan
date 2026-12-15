unit bare_local;
struct S { int x; S() { x = 1; } }
int main() { S s; return s.x; }
