unit union_ctor_mixed;
union U { int i; float f; }
int main() { U u = U(i = 1, f = 2); return u.i; }
