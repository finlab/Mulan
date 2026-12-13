unit promote_pointer_no_unsafe;

use cstd.stdio;

struct Inner { int x; int f() { return x; } }
struct W { Inner* p; promote *p; }
int main() { return 0; }