unit promote_claim_own;

use cstd.stdio;

struct A { int pad; int f() { return 1; } }
struct W { A a; int f; promote a{=a.f}; }
int main() { return 0; }