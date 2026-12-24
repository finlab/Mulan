unit delegate_null_call;

use cstd.stdio;

type F = delegate (int) => int;

int main() {
    // SAFETY: the test driver only writes to stdout through C stdio.
    unsafe {
        F f = null;
        int caught = 0;
        try {
            int r = f(1);
        } catch (Exception e) {
            caught += 1;
        }
        if caught != 1 {
            puts(c"delegate null");
            return 1;
        }
        puts(c"delegate null call ok");
    }
    return 0;
}