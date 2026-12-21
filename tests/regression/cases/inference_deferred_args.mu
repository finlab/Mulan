unit inference_deferred_args;

use cstd.stdio;
use std.result;

struct S {
    int a;
}

class Holder {
    int v;
    Holder() { v = 4; }
}

T identity<T>(T x) {
    return x;
}

int main() {
    Holder hp = identity(null);
    S s = identity({ a = 5 });
    Result<int, int> res = identity(Ok(6));
    int value = (move res).unwrap();
    int null_handle = 0;
    if hp == null { null_handle = 1; }
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        printf(c"%d %d %d\n", null_handle, s.a, value);
        if null_handle != 1 or s.a != 5 or value != 6 { return 1; }
    }
    return 0;
}
