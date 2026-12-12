unit promote_wrong_clause;

use cstd.stdio;

struct A { int pad; int f() { return 1; } }
struct B { int pad; int f() { return 2; } }
struct W { A a; B b; promote a; promote b{=a.f}; }
int main() { return 0; }