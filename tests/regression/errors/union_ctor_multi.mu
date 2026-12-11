unit union_ctor_multi;
union U { int i; float f; }
int main() { U u = U(1, 2); return u.i; }
