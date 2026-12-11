unit union_inherit;
interface I { int get() const; }
union U : I { int i; }
int main() { return 0; }
