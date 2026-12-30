unit issue643_const_offsetof_class;

class C { public int x; }
const int A = offsetof(C, x) as int;
int main() { return 0; }
