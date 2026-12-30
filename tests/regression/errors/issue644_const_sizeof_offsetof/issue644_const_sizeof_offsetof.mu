unit issue644_const_sizeof_offsetof;

struct P { int a; long b; }
int f() { return 0; }
const int A = offsetof(P, nope) as int;
const int B = sizeof(void) as int;
const int C = sizeof(f) as int;
int main() { return 0; }
