unit union_fnptr_read;
type Op = (int) => int;
union U { Op f; int i; }
int main() { U u = {}; Op op = u.f; return 0; }
