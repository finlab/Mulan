unit union_read_compound;
union U { int* p; int i; }
int main() { U u = {}; u.p += 1; return 0; }
