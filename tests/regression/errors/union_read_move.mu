unit union_read_move;
union U { bool b; int i; }
int main() { U u = {}; bool x = move u.b; return 0; }
