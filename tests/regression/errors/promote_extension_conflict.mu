unit promote_extension_conflict;

use cstd.stdio;

struct A { int pad; int f() { return 1; } }
struct W { A a; promote a; }
extend W { int f() { return 2; } }
int main() { return 0; }