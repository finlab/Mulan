unit union_init_multi;
union U { int i; float f; }
int main() { U u = { 1, 2 }; return u.i; }
