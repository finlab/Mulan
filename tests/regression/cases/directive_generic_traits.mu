// directive_generic_traits.mu — directive traits on a cross-unit constrained generic type
unit directive_generic_traits;

use cstd.stdio;
use std.vector;

#assert is_reference(Vector<int>)
#assert is_class(Vector<int>)
#assert not is_pod(Vector<int>)

#if is_reference(Vector<String>) and not is_pod(Vector<String>) and sizeof(Vector<int>) > 0 {
    const int OK = 1;
}
#else {
    #error "Vector directive traits"
}

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe { printf(c"ok=%d\n", OK); }
    return 0;
}
