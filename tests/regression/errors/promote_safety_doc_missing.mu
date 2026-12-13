unit promote_safety_doc_missing;

use cstd.stdio;

struct Inner { int x; int f() { return x; } }
struct W { Inner* p; unsafe promote *p; }
int main() { return 0; }