unit promote_unsafe_non_pointer;

use cstd.stdio;

struct Inner { int x; int f() { return x; } }
struct W {
    Inner i;
    /// # Safety
    /// i is a value field.
    unsafe promote i;
}
int main() { return 0; }