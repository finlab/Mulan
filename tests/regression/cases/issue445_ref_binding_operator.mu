unit issue445_ref_binding_operator;

use cstd.stdio;
use std.vector;

int main() {
    Vector<int> v = [1, 2, 3];
    {
        ref int r = v[0];
        r = 9;
    }
    if v[0] != 9 { return 1; }
    {
        const ref int cr = v[1];
        if cr != 2 { return 2; }
    }
    // SAFETY: the test prints through C stdio.
    unsafe { puts(c"ref binding operator ok"); }
    return 0;
}
