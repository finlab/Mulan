unit promote_pointer_scalar;

use cstd.stdio;

struct W {
    int* p;
    /// # Safety
    /// p points to a live int.
    unsafe promote *p;
}
int main() { return 0; }