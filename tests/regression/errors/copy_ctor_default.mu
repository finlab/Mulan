unit copy_ctor_default;
struct S { int x; S(const ref S o) { x = o.x; } ~S() { } void operator=(const ref S o) { x = o.x; } S(move S o) { x = o.x; } void operator=(move S o) { x = o.x; } }
int main() { S s = S(); return 0; }
