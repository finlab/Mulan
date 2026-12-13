unit promote_star_non_pointer;

use cstd.stdio;

struct Inner { int x; int f() { return x; } }
struct W {
    Inner i;
    promote *i;
}
int main() { return 0; }
