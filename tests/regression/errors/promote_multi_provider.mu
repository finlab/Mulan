unit promote_multi_provider;

use cstd.stdio;

struct A { int pad; int f() { return 1; } }
struct B { int pad; int f() { return 2; } }
struct W { A a; B b; promote a; promote b; }
int main() { return 0; }