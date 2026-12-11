unit union_read_index;
union U { bool[4] bs; int i; }
int main() { U u = {}; if u.bs[0] { return 1; } return 0; }
