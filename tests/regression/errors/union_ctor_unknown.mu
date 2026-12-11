unit union_ctor_unknown;
union U { int i; float f; }
int main() { U u = U(nope = 1); return u.i; }
