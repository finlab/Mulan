unit promote_duplicate;

use cstd.stdio;

struct A { int x; int f() { return x; } }
struct W { A a; promote a; promote a; }
int main() { return 0; }