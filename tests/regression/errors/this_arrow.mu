struct S { int x; int f() const { return this->x; } }
int main() { S s = {1}; return s.f() - 1; }
