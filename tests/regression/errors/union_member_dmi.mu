unit union_member_dmi;
union U { int i = 5; }
int main() { U u = {}; return u.i; }
