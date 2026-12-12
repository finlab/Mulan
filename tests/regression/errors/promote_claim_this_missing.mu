unit promote_claim_this_missing;

use cstd.stdio;

struct A { int pad; int f() { return 1; } }
struct W { A a; promote a{=this.f}; }
int main() { return 0; }