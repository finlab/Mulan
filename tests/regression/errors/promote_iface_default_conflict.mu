unit promote_iface_default_conflict;

use cstd.stdio;

interface I { int f() { return 1; } }
struct A { int pad; int f() { return 2; } }
struct W : I { A a; promote a; }
int main() { return 0; }