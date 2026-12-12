unit promote_own_conflict;

use cstd.stdio;

struct A { int pad; int f() { return 1; } }
struct W { A a; int f; promote a; }
int main() { return 0; }