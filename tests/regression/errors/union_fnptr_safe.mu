unit union_fnptr_safe;
type Op = (int) => int;
int inc(int x) { return x + 1; }
union U { Op op; int i; }
int main() { U u = { op = inc }; return u.op(1); }
