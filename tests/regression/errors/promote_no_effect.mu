unit promote_no_effect;

use cstd.stdio;

struct A { int f; int g() { return f; } }
struct W { A a; int f; promote a{this.f}; }
int main() { return 0; }