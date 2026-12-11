unit union_init_multi_named;
union U { int i; float f; }
int main() { U u = { i = 1, f = 2 }; return u.i; }
