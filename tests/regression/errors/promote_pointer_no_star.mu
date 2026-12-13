unit promote_pointer_no_star;

use cstd.stdio;

struct Inner { int x; int f() { return x; } }
struct W {
    Inner* p;
    /// # Safety
    /// p is a pointer; promoting the pointer itself is not allowed.
    unsafe promote p;
}
int main() { return 0; }
